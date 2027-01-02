/**
 * TextBlock.cpp
 *
 * 描画用コア (FontSet / TextBlock / GlyphAtlas)
 *
 * 文字の位置は StyledLayout::getPlacements()、文字セルは TextureAtlas::rasterizeGlyphCell() /
 * makeKey() で作る。
 */

#include "richtext/TextBlock.hpp"

#include "richtext/Appearance.hpp"
#include "richtext/FontBackend.hpp"
#include "richtext/FontManager.hpp"
#include "richtext/StyledLayout.hpp"
#include "richtext/TextStyle.hpp"
#include "richtext/TextureAtlas.hpp"

#include <minikin/LocaleList.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>
#include <unordered_map>

namespace richtext {

namespace {

// UTF-8 → UTF-16（壊れたバイトは読み飛ばす）
std::u16string Utf8ToUtf16(const std::string &s)
{
  std::u16string out;
  out.reserve(s.size());
  size_t i = 0, n = s.size();
  while (i < n) {
    uint32_t c = static_cast<unsigned char>(s[i]);
    uint32_t cp;
    int len;
    if (c < 0x80) { cp = c; len = 1; }
    else if ((c & 0xE0) == 0xC0) { cp = c & 0x1F; len = 2; }
    else if ((c & 0xF0) == 0xE0) { cp = c & 0x0F; len = 3; }
    else if ((c & 0xF8) == 0xF0) { cp = c & 0x07; len = 4; }
    else { i++; continue; }
    if (i + len > n) break;
    bool ok = true;
    for (int k = 1; k < len; k++) {
      uint32_t cc = static_cast<unsigned char>(s[i + k]);
      if ((cc & 0xC0) != 0x80) { ok = false; break; }
      cp = (cp << 6) | (cc & 0x3F);
    }
    if (! ok) { i++; continue; }
    i += len;
    if (cp < 0x10000) {
      out.push_back(static_cast<char16_t>(cp));
    } else if (cp <= 0x10FFFF) {
      cp -= 0x10000;
      out.push_back(static_cast<char16_t>(0xD800 | (cp >> 10)));
      out.push_back(static_cast<char16_t>(0xDC00 | (cp & 0x3FF)));
    }
  }
  return out;
}

/// 1 行モードで折り返さないための幅
const float LINE_MAX_WIDTH = 100000.0f;

/**
 * 文字セルを倍率 k で描くための値一式。大きさを持つものすべてに倍率を掛けて、大きい文字として描く
 * （画像を後で拡大縮小しないので、縁取りも文字も劣化しない）。描き終わった画像の大きさが同じなら
 * セルの鍵も同じになり、別の倍率で組んだものともセルを共有できる
 */
struct ScaledPlacement {
  StyledLayout::GlyphPlacement placement;
  TextStyle style;
  Appearance appearance;

  ScaledPlacement(const StyledLayout::GlyphPlacement &pl, const TextStyle &st, const Appearance &app, float k)
    : placement(pl), style(st)
  {
    placement.glyph.fontSize *= k;
    placement.glyph.advance *= k;
    for (auto &d : placement.decorations) {
      d.x *= k;
      d.y *= k;
      d.width *= k;
      d.height *= k;
    }
    style.fontSize *= k;
    for (DrawStyle ds : app.getStyles()) {
      ds.offsetX *= k;
      ds.offsetY *= k;
      if (ds.type == DrawStyle::Type::Stroke) {
        ds.strokeWidth *= k;
        appearance.addStroke(ds);
      } else {
        appearance.addFill(ds);
      }
    }
  }
};

/// 正の有限な倍率だけを受ける
float ValidScale(float v) { return (v > 0.0f && std::isfinite(v)) ? v : 1.0f; }

/// 改行を \n にそろえる
std::string NormalizeNewline(const std::string &s)
{
  std::string out;
  out.reserve(s.size());
  for (size_t i = 0; i < s.size(); i++) {
    if (s[i] == 0x0d) {
      out += (char)0x0a;
      if (i + 1 < s.size() && s[i + 1] == 0x0a)
        i++;
    } else {
      out += s[i];
    }
  }
  return out;
}

//----------------------------------------------------------------------
// <eval> の置き換え
//
// <eval name='...' alt='...'/> を「eval で引いた文字列 → alt → 空」で置き換える。
// 置き換えた文字列はタグとして解釈させないようエスケープする。
// richtext 側の eval は値が無いと name を表示するので、ここで先に置き換える。
//----------------------------------------------------------------------

std::string EscapeText(const std::string &s)
{
  std::string out;
  for (char c : s) {
    switch (c) {
    case '<': out += "&lt;"; break;
    case '>': out += "&gt;"; break;
    case '&': out += "&amp;"; break;
    default: out += c; break;
    }
  }
  return out;
}

std::string ExpandEval(const std::string &text, const TextBlock::Eval &eval)
{
  std::string out;
  size_t pos = 0;
  while (pos < text.size()) {
    size_t start = text.find("<eval", pos);
    if (start == std::string::npos) {
      out.append(text, pos, std::string::npos);
      break;
    }
    const size_t after = start + 5;
    if (after < text.size() && ! (text[after] == ' ' || text[after] == 0x09 || text[after] == '/' || text[after] == '>')) {
      out.append(text, pos, after - pos);
      pos = after;
      continue;
    }
    // 引用符の中を飛ばしながらタグの終わりを探し、属性を読む
    std::map<std::string, std::string> attrs;
    size_t i = after;
    bool closed = false;
    while (i < text.size()) {
      const char c = text[i];
      if (c == '>') { closed = true; i++; break; }
      if (c == ' ' || c == 0x09 || c == '/' || c == 0x0d || c == 0x0a) { i++; continue; }
      size_t k = i;
      while (k < text.size() && text[k] != '=' && text[k] != '>' && text[k] != ' ' && text[k] != '/')
        k++;
      std::string key = text.substr(i, k - i);
      std::string value;
      i = k;
      if (i < text.size() && text[i] == '=') {
        i++;
        if (i < text.size() && (text[i] == 0x27 || text[i] == '"')) {
          const char q = text[i++];
          size_t e = text.find(q, i);
          if (e == std::string::npos) e = text.size();
          value = text.substr(i, e - i);
          i = (e < text.size()) ? e + 1 : e;
        } else {
          size_t e = i;
          while (e < text.size() && text[e] != ' ' && text[e] != '>' && text[e] != '/')
            e++;
          value = text.substr(i, e - i);
          i = e;
        }
      }
      if (! key.empty())
        attrs[key] = value;
    }
    if (! closed) {
      out.append(text, pos, std::string::npos);
      break;
    }
    out.append(text, pos, start - pos);
    std::string value;
    bool found = false;
    auto name = attrs.find("name");
    if (eval && name != attrs.end())
      found = eval(name->second, value);
    if (! found) {
      auto alt = attrs.find("alt");
      value = (alt != attrs.end()) ? alt->second : std::string();
    }
    out += EscapeText(value);
    pos = i;
  }
  return out;
}

Appearance ToAppearance(const BlockStyle &s)
{
  Appearance app;
  for (const auto &d : s.draw) {
    if (d.type == BlockDraw::Stroke) {
      DrawStyle stroke = DrawStyle::stroke(d.color, d.width, d.x, d.y);
      stroke.strokeJoin = d.join == BlockDraw::Round ? StrokeJoin::Round
        : d.join == BlockDraw::Bevel ? StrokeJoin::Bevel : StrokeJoin::Miter;
      app.addStroke(stroke);
    } else
      app.addFill(d.color, d.x, d.y);
  }
  if (app.isEmpty())
    app = Appearance::defaultAppearance();
  return app;
}

TextStyle ToTextStyle(const BlockStyle &s,
                                const std::shared_ptr<minikin::FontCollection> &coll,
                                uint32_t localeId)
{
  TextStyle t;
  t.fontCollection = coll;
  t.fontSize = s.fontSize;
  t.fontWeight = static_cast<uint16_t>(std::max(1, std::min(1000, s.fontWeight)));
  t.italic = s.italic;
  t.letterSpacing = s.letterSpacing;
  t.wordSpacing = s.wordSpacing;
  t.fontWidth = s.fontWidth;
  t.scaleX = s.scaleX;
  t.skewX = s.skewX;
  t.localeId = localeId;
  return t;
}

} // namespace

//==============================================================================
// FontSet
//==============================================================================

struct FontSet::Impl {
    /**
     * ある時点の登録内容。中身は書き換えず、変更時に丸ごと差し替える
     * （組版は始めに取った State を最後まで使う）
     */
    struct State {
        uint32_t revision = 1;
        FontSnapshot fonts;
        std::vector<std::string> defaultChain;
        std::map<std::string, std::vector<std::string>> members;    ///< コレクション → フォント名

        mutable std::mutex cacheMutex;
        mutable std::map<std::vector<std::string>, std::shared_ptr<minikin::FontCollection>> cache;

        std::shared_ptr<minikin::FontCollection> collection(const std::vector<std::string>& chainIn) const {
            const auto& chain = chainIn.empty() ? defaultChain : chainIn;
            if (chain.empty()) return nullptr;
            std::lock_guard<std::mutex> lock(cacheMutex);
            auto it = cache.find(chain);
            if (it != cache.end()) return it->second;

            std::shared_ptr<minikin::FontCollection> coll;
            // 並びが 1 要素で名前付きコレクションなら、それをそのまま使う
            if (chain.size() == 1) coll = fonts.getCollection(chain[0]);
            if (!coll) {
                // コレクション名が混ざっていれば中身のフォント名に展開する
                std::vector<std::string> names;
                for (const auto& n : chain) {
                    auto c = members.find(n);
                    if (c != members.end()) names.insert(names.end(), c->second.begin(), c->second.end());
                    else names.push_back(n);
                }
                coll = fonts.createCollection(names);
            }
            cache[chain] = coll;
            return coll;
        }
    };

    /// ローダとメモリ上のフォント。FontManager のローダから参照する
    struct Source {
        std::mutex mutex;
        FontByteLoader loader;
        std::map<std::string, FontBytes> memory;    ///< 登録中のものだけ。開いた後は face が持つ
        std::vector<std::weak_ptr<std::vector<uint8_t>>> copies;    ///< 複製して登録したもの
        uint64_t serial = 0;

        /// 複製を作る。同じ内容の複製がまだ使われていれば、それを返す（太さ違いの登録で増やさない）
        FontBytes copy(const void* data, size_t size) {
            std::lock_guard<std::mutex> lock(mutex);
            for (size_t i = 0; i < copies.size();) {
                auto bytes = copies[i].lock();
                if (!bytes) {
                    copies.erase(copies.begin() + i);
                    continue;
                }
                if (bytes->size() == size && std::memcmp(bytes->data(), data, size) == 0) return bytes;
                ++i;
            }
            const auto* p = static_cast<const uint8_t*>(data);
            auto bytes = std::make_shared<std::vector<uint8_t>>(p, p + size);
            copies.push_back(bytes);
            return bytes;
        }
    };

    FontManager manager;
    std::shared_ptr<Source> source = std::make_shared<Source>();

    std::mutex editMutex;           ///< State の作成と差し替えを 1 つずつ行う
    mutable std::mutex stateMutex;  ///< state の差し替えを守る
    std::shared_ptr<const State> state = std::make_shared<State>();

    const std::shared_ptr<FontBackend> backend;     ///< ホストの機構。無ければ既定のもの

    explicit Impl(std::shared_ptr<FontBackend> b) : backend(std::move(b)) {
        if (backend) manager.setFontBackend(backend);
        installLoader();
    }

    void installLoader() {
        manager.setFontDataLoader([src = source](const std::string& path) -> FontDataBuffer {
            FontByteLoader loader;
            {
                std::lock_guard<std::mutex> lock(src->mutex);
                auto m = src->memory.find(path);
                if (m != src->memory.end()) return m->second;
                loader = src->loader;
            }
            return loader ? loader(path) : nullptr;
        });
    }

    /// メモリ上のフォントを、add(path) の間だけローダから引けるようにして登録する
    template <typename F>
    bool addBytes(const std::string& name, FontBytes bytes, F&& add) {
        if (!bytes || bytes->empty() || backend) return false;
        std::string path;
        {
            // ローダに渡るパスと重ならない名前で一時的に置く
            std::lock_guard<std::mutex> lock(source->mutex);
            path = std::string("\x01mem:") + std::to_string(++source->serial) + ":" + name;
            source->memory[path] = std::move(bytes);
        }
        const bool ok = add(path);
        std::lock_guard<std::mutex> lock(source->mutex);
        source->memory.erase(path);
        return ok;
    }

    std::shared_ptr<const State> current() const {
        std::lock_guard<std::mutex> lock(stateMutex);
        return state;
    }

    /// 今の登録内容から次の State を作って差し替える
    template <typename F>
    void publish(F&& edit) {
        std::lock_guard<std::mutex> editLock(editMutex);
        auto now = current();
        auto next = std::make_shared<State>();
        next->revision = now->revision + 1;
        next->fonts = manager.snapshot();
        next->defaultChain = now->defaultChain;
        next->members = now->members;
        edit(*next);
        std::shared_ptr<const State> done = std::move(next);
        std::lock_guard<std::mutex> lock(stateMutex);
        state.swap(done);
    }
};

FontSet::FontSet(std::shared_ptr<FontBackend> backend) : impl_(new Impl(std::move(backend))) {}
FontSet::~FontSet() = default;

std::shared_ptr<FontSet> FontSet::create() {
    return create(nullptr);
}

std::shared_ptr<FontSet> FontSet::create(std::shared_ptr<FontBackend> backend) {
    return std::shared_ptr<FontSet>(new FontSet(std::move(backend)));
}

void FontSet::setLoader(FontByteLoader loader) {
    std::lock_guard<std::mutex> lock(impl_->source->mutex);
    impl_->source->loader.swap(loader);
}

bool FontSet::addFont(const std::string& name, const std::string& path, int faceIndex) {
    const bool ok = impl_->manager.registerFont(path, name, faceIndex);
    impl_->publish([](Impl::State&) {});
    return ok;
}

bool FontSet::addFont(const std::string& name, FontBytes bytes, int faceIndex) {
    return impl_->addBytes(name, std::move(bytes), [&](const std::string& path) { return addFont(name, path, faceIndex); });
}

bool FontSet::addFont(const std::string& name, const void* data, size_t size, int faceIndex) {
    if (!data || size == 0 || impl_->backend) return false;
    return addFont(name, impl_->source->copy(data, size), faceIndex);
}

bool FontSet::addFontStyle(const std::string& name, const std::string& path, int faceIndex,
                           int weight, bool italic) {
    const auto w = static_cast<uint16_t>(std::max(1, std::min(1000, weight)));
    const bool ok = impl_->manager.registerFontStyle(path, name, w, italic, faceIndex);
    if (ok) impl_->publish([](Impl::State&) {});
    return ok;
}

bool FontSet::addFontStyle(const std::string& name, FontBytes bytes, int faceIndex, int weight, bool italic) {
    return impl_->addBytes(name, std::move(bytes), [&](const std::string& path) {
        return addFontStyle(name, path, faceIndex, weight, italic);
    });
}

bool FontSet::addFontStyle(const std::string& name, const void* data, size_t size, int faceIndex,
                           int weight, bool italic) {
    if (!data || size == 0 || impl_->backend) return false;
    return addFontStyle(name, impl_->source->copy(data, size), faceIndex, weight, italic);
}

bool FontSet::removeFont(const std::string& name) {
    if (!impl_->manager.unregisterFont(name)) return false;
    impl_->publish([](Impl::State&) {});
    return true;
}

bool FontSet::addCollection(const std::string& name, const std::vector<std::string>& fontNames) {
    const bool ok = impl_->manager.registerCollection(name, fontNames);
    impl_->publish([&](Impl::State& s) {
        if (ok) s.members[name] = fontNames;
    });
    return ok;
}

void FontSet::setDefaultChain(const std::vector<std::string>& names) {
    impl_->publish([&](Impl::State& s) { s.defaultChain = names; });
}

std::vector<std::string> FontSet::defaultChain() const { return impl_->current()->defaultChain; }
uint32_t FontSet::revision() const { return impl_->current()->revision; }

void FontSet::clear() {
    impl_->manager.terminate();
    if (impl_->backend) impl_->manager.setFontBackend(impl_->backend);
    impl_->installLoader();
    setLoader(nullptr);
    impl_->publish([](Impl::State& s) {
        s.defaultChain.clear();
        s.members.clear();
    });
}

uint32_t FontSet::localeId(const std::string& locale) {
    return locale.empty() ? 0 : minikin::registerLocaleList(locale);
}

//==============================================================================
// TextBlock
//==============================================================================

namespace {

typedef TextureAtlas::GlyphKey CellKey;
typedef TextureAtlas::GlyphKeyHash CellKeyHash;

/// 文字セル 1 個 (外観・変形込みで描いてインクの範囲で切り抜いたもの)
struct CellImage {
  GlyphCell cell;
  bool empty = true; ///< インクが無い (空白など)
};

typedef std::unordered_map<CellKey, std::shared_ptr<CellImage>, CellKeyHash> cell_image_map;

} // namespace

struct TextBlock::Impl {
  // 1 文字ぶんの配置 (本文・ルビ・注記)
  struct Glyph {
    CellKey key;
    std::shared_ptr<CellImage> image;
    float penX, penY; ///< 枠左上から見たペン位置 (glyph.x/y を足したもの)
    int ordinal;      ///< 論理文字の序数 (ルビ・注記は親文字の序数)
  };

  StyledLayout layout;
  std::vector<Glyph> glyphs;
  std::vector<std::pair<CellKey, std::shared_ptr<CellImage>>> cells; ///< images を出てきた順に並べたもの
  cell_image_map images;          ///< このレイアウトが使うセル (キーごとに 1 つ)
  std::vector<int> ordinalDelay;  ///< 序数 → 表示開始時間 (ms)。未指定は -1
  std::vector<float> ordinalTime; ///< 序数 → CalcShowCount 用の時間
  int charCount = 0;
  float width = 0.0f, height = 0.0f, totalDelay = 0.0f;
  float textScale = 1.0f, renderScale = 1.0f;
  std::vector<BlockLine> lines;
  bool valid = false;
  bool unsupported = false;
  std::shared_ptr<FontSet> fonts;
  uint32_t fontRevision = 0;

  void Clear() {
    layout = StyledLayout();
    glyphs.clear();
    images.clear();
    cells.clear();
    fontRevision = 0;
    ordinalDelay.clear();
    ordinalTime.clear();
    charCount = 0;
    width = height = totalDelay = 0.0f;
    textScale = renderScale = 1.0f;
    lines.clear();
    valid = false;
    unsupported = false;
  }
};

TextBlock::TextBlock(std::shared_ptr<FontSet> fonts) : impl_(new Impl()) {
    impl_->fonts = std::move(fonts);
}
TextBlock::~TextBlock() = default;
TextBlock::TextBlock(TextBlock&&) noexcept = default;
TextBlock& TextBlock::operator=(TextBlock&&) noexcept = default;

void TextBlock::clear() { impl_->Clear(); }
bool TextBlock::isValid() const { return impl_->valid; }
uint32_t TextBlock::fontRevision() const { return impl_->fontRevision; }
int TextBlock::charCount() const { return impl_->charCount; }
float TextBlock::textWidth() const { return impl_->width; }
float TextBlock::textHeight() const { return impl_->height; }
const std::vector<BlockLine>& TextBlock::lines() const { return impl_->lines; }
float TextBlock::totalDelay() const { return impl_->totalDelay; }
bool TextBlock::hasUnsupportedFeatures() const { return impl_->unsupported; }

/**
 * 組む。文字の位置は StyledLayout::getPlacements() (本文・ルビ・縦組みの注記を含む最終位置)、
 * 文字セルは TextureAtlas::rasterizeGlyphCell() / makeKey() で作る (下線・取り消し線も
 * 文字ごとに切ってセルに描き込まれる)。
 *
 * textScale は、枠を 1/textScale 倍にして等倍で組み、できた座標と画像の倍率で戻す。タグの中の
 * 大きさも含めて、すべてに同じ倍率が掛かる。組んだ座標は、公開する値にするとき textScale を掛ける。
 */
bool TextBlock::build(const std::string &text, const Params &p, const Eval &eval)
{
  Impl &im = *impl_;
  im.Clear();

  // 以後はこの時点の登録内容だけを使う（途中で登録・解除されても影響を受けない）
  if (! im.fonts)
    return false;
  const std::shared_ptr<const FontSet::Impl::State> fonts = im.fonts->impl_->current();
  im.fontRevision = fonts->revision;
  auto coll = fonts->collection(p.fontChain);
  if (! coll) {
    // フォントが無ければ組めない
    return false;
  }
  uint32_t localeId = FontSet::localeId(p.locale);

  std::map<std::string, TextStyle> styles;
  std::map<std::string, Appearance> appearances;
  for (const auto &kv : p.styles) {
    styles[kv.first] = ToTextStyle(kv.second, coll, localeId);
    appearances[kv.first] = ToAppearance(kv.second);
  }
  if (styles.find("default") == styles.end()) {
    BlockStyle def;
    styles["default"] = ToTextStyle(def, coll, localeId);
    appearances["default"] = ToAppearance(def);
  }

  const int writingMode = std::max(0, std::min(2, p.writingMode));
  const bool vertical = writingMode != 0;
  // 縦組みは常に矩形として組む
  const bool lineMode = (p.mode == Line) && ! vertical;
  const bool useAdvance = p.alignBasis == AlignAdvance || (lineMode && p.measureOnly);

  const float textScale = im.textScale = ValidScale(p.textScale);
  im.renderScale = ValidScale(p.renderScale);
  const float cellScale = im.renderScale * textScale;     // 組んだ座標 → 画像の画素
  const float boxWidth = p.width / textScale, boxHeight = p.height / textScale;

  // 文章の向き (横書きだけ)。ltr / rtl は段落の向きを固定し、rtl は左右の揃えを入れ替える
  const int direction = vertical ? 0 : p.direction;
  if (direction == 1 || direction == 2) {
    for (auto &kv : styles)
      kv.second.bidi = (direction == 2) ? minikin::Bidi::RTL : minikin::Bidi::LTR;
  }
  int hAlign = std::max(0, std::min(3, p.hAlign));
  if (direction == 2 && (hAlign == AlignLeft || hAlign == AlignRight))
    hAlign = AlignRight - hAlign;

  im.layout.setFontResolver([fonts](const std::string &name) { return fonts->fonts.resolve(name); });
  im.layout.setBreakStrategy(static_cast<ParagraphLayout::BreakStrategy>(
    std::max(0, std::min(2, p.breakStrategy))));
  im.layout.setWritingMode(static_cast<StyledLayout::WritingMode>(writingMode));
  im.layout.setLinePitch(p.linePitch);
  im.layout.setAutoSpace(p.autoSpace);

  const std::u16string body = Utf8ToUtf16(NormalizeNewline(ExpandEval(text, eval)));
  if (lineMode) {
    // 1 行: 折り返さない幅で左揃えに組み、描いた範囲を実測してから揃える
    im.layout.layout(body, LINE_MAX_WIDTH, 0.0f,
                     ParagraphLayout::HAlign::Left, ParagraphLayout::VAlign::Top,
                     styles, appearances, p.lineSpacing);
  } else {
    // 矩形: 枠・揃え・行間をそのまま渡す
    im.layout.layout(body, boxWidth, boxHeight,
                     static_cast<ParagraphLayout::HAlign>(hAlign),
                     static_cast<ParagraphLayout::VAlign>(std::max(0, std::min(2, p.vAlign))),
                     styles, appearances, p.lineSpacing);
  }

  im.valid = true;
  if (! im.layout.isValid())
    return true; // 空文字列

  const auto &parsed = im.layout.getParsed();
  im.unsupported = ! parsed.graphics.empty();

  // 文字セルを作りながら並べる
  typedef StyledLayout::GlyphPlacement Placement;
  std::vector<size_t> baseIndices;
  float inkL = 0, inkT = 0, inkR = 0, inkB = 0;
  bool hasInk = false;
  for (const auto &pl : im.layout.getPlacements()) {
    if (! pl.glyph.font)
      continue;
    const TextStyle &style = im.layout.getPlacementStyle(pl);
    const Appearance &app = im.layout.getPlacementAppearance(pl);
    if (pl.kind == Placement::Kind::Base)
      baseIndices.push_back(pl.charIndex);
    if (p.measureOnly)
      continue;
    std::unique_ptr<ScaledPlacement> scaled;
    if (cellScale != 1.0f)
      scaled.reset(new ScaledPlacement(pl, style, app, cellScale));
    const Placement &cellPl = scaled ? scaled->placement : pl;
    const TextStyle &cellStyle = scaled ? scaled->style : style;
    const Appearance &cellApp = scaled ? scaled->appearance : app;
    Impl::Glyph rec;
    rec.key = TextureAtlas::makeKey(cellPl, cellStyle, cellApp);
    auto found = im.images.find(rec.key);
    if (found == im.images.end()) {
      auto image = std::make_shared<CellImage>();
      if (TextureAtlas::rasterizeGlyphCell(cellPl, cellStyle, cellApp, image->cell)) {
        for (uint32_t px : image->cell.pixels) {
          if (px >> 24) {
            image->empty = false;
            break;
          }
        }
      }
      found = im.images.emplace(rec.key, image).first;
      im.cells.emplace_back(rec.key, image);
    }
    rec.image = found->second;
    rec.penX = pl.glyph.x;
    rec.penY = pl.glyph.y;
    rec.ordinal = static_cast<int>(pl.charIndex); // 後で序数に置き換える
    if (! rec.image->empty) {
      const auto &c = rec.image->cell;
      const float l = rec.penX + c.offsetX / cellScale, t = rec.penY + c.offsetY / cellScale;
      const float r = l + c.width / cellScale, b = t + c.height / cellScale;
      if (! hasInk) {
        inkL = l; inkT = t; inkR = r; inkB = b;
        hasInk = true;
      } else {
        inkL = std::min(inkL, l); inkT = std::min(inkT, t);
        inkR = std::max(inkR, r); inkB = std::max(inkB, b);
      }
    }
    im.glyphs.push_back(rec);
  }

  auto alignLine = [&](float w) {
    if (boxWidth <= 0)
      return 0.0f;
    return hAlign == AlignCenter ? (boxWidth - w) * 0.5f : hAlign == AlignRight ? boxWidth - w : 0.0f;
  };
  const auto &lines = im.layout.getLines();
  std::vector<float> lineShift(lines.size(), 0.0f);       // 1 行モードで揃えるための横のずれ
  // 字間は文字の前後に半分ずつ付いている。1 行モードを送り幅で揃えるときは、行の両端の分を除く
  const bool trimSpacing = lineMode && useAdvance;
  auto lineLeft = [&](const StyledLayout::Line &ln) {
    return trimSpacing ? ln.left + ln.spacingLeft : ln.left;
  };
  auto lineAdvance = [&](const StyledLayout::Line &ln) {
    return trimSpacing ? ln.advance - ln.spacingLeft - ln.spacingRight : ln.advance;
  };
  if (lineMode && useAdvance) {
    // 送り幅を、行ごとに枠の幅に対して揃える
    for (size_t i = 0; i < lines.size(); i++)
      lineShift[i] = alignLine(lineAdvance(lines[i])) - lineLeft(lines[i]);
    for (auto &rec : im.glyphs) {
      size_t i = 0;
      while (i + 1 < lines.size() && static_cast<size_t>(rec.ordinal) >= lines[i + 1].charStart)
        i++;
      if (i < lines.size())
        rec.penX += lineShift[i];
    }
  } else if (lineMode) {
    // 描いた範囲の幅を枠の幅 (width > 0 のとき) に対して揃える。縦は枠の上端
    const float inkW = hasInk ? inkR - inkL : 0.0f;
    const float dx = alignLine(inkW) - (hasInk ? inkL : 0.0f);
    for (auto &rec : im.glyphs)
      rec.penX += dx;
    lineShift.assign(lines.size(), dx);
    im.width = inkW;
    im.height = hasInk ? inkB - inkT : 0.0f;
  } else {
    const auto &bounds = im.layout.getBounds();
    im.width = bounds.width;
    im.height = bounds.height;
  }
  if (useAdvance && ! vertical) {
    im.width = 0.0f;
    for (const auto &ln : lines)
      im.width = std::max(im.width, lineAdvance(ln));
    im.height = im.layout.getTextHeight();
  }
  im.width *= textScale;
  im.height *= textScale;

  // 本文の UTF-16 位置 → 論理文字の序数。ルビ・注記は親文字の序数を使う
  std::sort(baseIndices.begin(), baseIndices.end());
  baseIndices.erase(std::unique(baseIndices.begin(), baseIndices.end()), baseIndices.end());
  im.charCount = static_cast<int>(baseIndices.size());
  for (auto &rec : im.glyphs) {
    auto it = std::upper_bound(baseIndices.begin(), baseIndices.end(), static_cast<size_t>(rec.ordinal));
    rec.ordinal = (it == baseIndices.begin()) ? 0 : static_cast<int>(it - baseIndices.begin()) - 1;
  }

  auto ordinalAt = [&](size_t index) {    // index より前にある論理文字の数
    return static_cast<int>(std::lower_bound(baseIndices.begin(), baseIndices.end(), index) - baseIndices.begin());
  };
  for (size_t i = 0; i < lines.size(); i++) {
    const auto &ln = lines[i];
    BlockLine out;
    out.baselineY = ln.baseline * textScale;
    out.left = (lineLeft(ln) + lineShift[i]) * textScale;
    out.advance = lineAdvance(ln) * textScale;
    out.charBegin = ordinalAt(ln.charStart);
    out.charEnd = ordinalAt(ln.charEnd);
    im.lines.push_back(out);
  }

  // 表示タイミング
  std::unordered_map<size_t, float> delayMap;
  for (const auto &rt : im.layout.getResolvedTimings())
    delayMap[static_cast<size_t>(rt.charIndex)] = rt.delay;
  bool hasTiming = false;
  for (const auto &t : parsed.timings) {
    if (t.type != TimingEntry::Type::Char || t.delayMs >= 0.0f || t.delayPercent != 100.0f) {
      hasTiming = true;
      break;
    }
  }
  im.ordinalDelay.assign(im.charCount, -1);
  im.ordinalTime.assign(im.charCount, 0.0f);
  float last = 0.0f;
  for (int i = 0; i < im.charCount; i++) {
    // 時間の指定が無い文字は 0 (最初から出ている) とみなす
    auto it = delayMap.find(baseIndices[i]);
    float t = (it != delayMap.end()) ? it->second : 0.0f;
    im.ordinalTime[i] = t;
    if (hasTiming && it != delayMap.end())
      im.ordinalDelay[i] = static_cast<int>(std::lround(it->second));
    last = std::max(last, t);
  }
  im.totalDelay = std::max(last, im.layout.getTotalRenderDelay());
  return true;
}

/// その時刻までに表示時刻を迎えた文字の数 (焼き込みの delayMs と同じ数え方)
int TextBlock::calcShowCount(float ms) const
{
  const Impl &im = *impl_;
  int n = 0;
  for (int i = 0; i < im.charCount; i++)
    if (im.ordinalTime[i] <= ms)
      n++;
  return n;
}

//==============================================================================
// GlyphAtlas
//==============================================================================

struct GlyphAtlas::Impl {
  struct Page {
    std::vector<uint32_t> pixels;
    int shelfX = 0, shelfY = 0, shelfH = 0;
    int dirtyL = 0, dirtyT = 0, dirtyR = 0, dirtyB = 0; ///< R/B は排他。空なら L >= R

    void markDirty(int l, int t, int r, int b) {
      if (dirtyL >= dirtyR || dirtyT >= dirtyB) {
        dirtyL = l; dirtyT = t; dirtyR = r; dirtyB = b;
      } else {
        dirtyL = std::min(dirtyL, l); dirtyT = std::min(dirtyT, t);
        dirtyR = std::max(dirtyR, r); dirtyB = std::max(dirtyB, b);
      }
    }
  };

  struct Cell {
    int page;           ///< -1 は描くものが無い (空白など)
    int x, y, w, h;
    float offX, offY;   ///< ペン位置からセル左上へのずれ
  };

  int pageSize, maxPages;
  std::vector<Page> pages;
  std::unordered_map<CellKey, Cell, CellKeyHash> cells;

  static const int PADDING = 1; ///< セルの周りに空ける透明画素

  bool Allocate(int w, int h, int &page, int &x, int &y) {
    const int pw = w + PADDING * 2, ph = h + PADDING * 2;
    if (pw > pageSize || ph > pageSize)
      return false;
    for (size_t i = 0; i <= pages.size(); i++) {
      if (i == pages.size()) {
        if (static_cast<int>(pages.size()) >= maxPages)
          return false;
        Page np;
        np.pixels.assign(static_cast<size_t>(pageSize) * pageSize, 0);
        np.markDirty(0, 0, pageSize, pageSize); // 新しいページは最初に全面を渡す
        pages.push_back(std::move(np));
      }
      Page &pg = pages[i];
      int sx = pg.shelfX, sy = pg.shelfY, sh = pg.shelfH;
      if (sx + pw > pageSize) {
        sx = 0;
        sy += sh;
        sh = 0;
      }
      if (sy + ph > pageSize)
        continue; // このページには入らない
      pg.shelfX = sx + pw;
      pg.shelfY = sy;
      pg.shelfH = std::max(sh, ph);
      page = static_cast<int>(i);
      x = sx + PADDING;
      y = sy + PADDING;
      return true;
    }
    return false;
  }

  bool AddCell(const CellKey &key, const CellImage &image) {
    if (cells.find(key) != cells.end())
      return true;
    Cell cell;
    cell.offX = image.cell.offsetX;
    cell.offY = image.cell.offsetY;
    if (image.empty) {
      cell.page = -1;
      cell.x = cell.y = cell.w = cell.h = 0;
      cells[key] = cell;
      return true;
    }
    const int cw = image.cell.width, ch = image.cell.height;
    int page, ax, ay;
    if (! Allocate(cw, ch, page, ax, ay))
      return false;

    Page &pg = pages[page];
    // 周りの余白ごと書く (前に載っていた画素を消すため)
    const int ex = ax - PADDING, ey = ay - PADDING;
    const int ew = cw + PADDING * 2, eh = ch + PADDING * 2;
    for (int yy = 0; yy < eh; yy++) {
      uint32_t *dst = &pg.pixels[static_cast<size_t>(ey + yy) * pageSize + ex];
      std::memset(dst, 0, sizeof(uint32_t) * ew);
      const int sy = yy - PADDING;
      if (sy >= 0 && sy < ch)
        std::memcpy(dst + PADDING, &image.cell.pixels[static_cast<size_t>(sy) * cw], sizeof(uint32_t) * cw);
    }
    pg.markDirty(ex, ey, ex + ew, ey + eh);

    cell.page = page;
    cell.x = ax;
    cell.y = ay;
    cell.w = cw;
    cell.h = ch;
    cells[key] = cell;
    return true;
  }
};

GlyphAtlas::GlyphAtlas(int pageSize, int maxPages) : impl_(new Impl())
{
  impl_->pageSize = std::max(64, pageSize);
  impl_->maxPages = std::max(1, maxPages);
}

GlyphAtlas::~GlyphAtlas() = default;
GlyphAtlas::GlyphAtlas(GlyphAtlas&&) noexcept = default;
GlyphAtlas& GlyphAtlas::operator=(GlyphAtlas&&) noexcept = default;

void GlyphAtlas::clear()
{
  impl_->cells.clear();
  for (auto &pg : impl_->pages) {
    pg.shelfX = pg.shelfY = pg.shelfH = 0;
  }
}

bool GlyphAtlas::add(const TextBlock &block)
{
  bool ok = true;
  for (const auto &kv : block.impl_->cells) {
    if (! impl_->AddCell(kv.first, *kv.second))
      ok = false;
  }
  return ok;
}

void GlyphAtlas::commit(const Upload &upload)
{
  for (size_t i = 0; i < impl_->pages.size(); i++) {
    auto &pg = impl_->pages[i];
    if (pg.dirtyL >= pg.dirtyR || pg.dirtyT >= pg.dirtyB)
      continue;
    const int ps = impl_->pageSize;
    if (upload) {
      upload(static_cast<int>(i), pg.dirtyL, pg.dirtyT, pg.dirtyR - pg.dirtyL, pg.dirtyB - pg.dirtyT,
             &pg.pixels[static_cast<size_t>(pg.dirtyT) * ps + pg.dirtyL], ps * 4);
    }
    pg.dirtyL = pg.dirtyT = pg.dirtyR = pg.dirtyB = 0;
  }
}

int GlyphAtlas::pageCount() const { return static_cast<int>(impl_->pages.size()); }
int GlyphAtlas::pageSize() const { return impl_->pageSize; }
int GlyphAtlas::cellCount() const { return static_cast<int>(impl_->cells.size()); }

const uint32_t *GlyphAtlas::pagePixels(int page) const
{
  if (page < 0 || page >= pageCount())
    return nullptr;
  return impl_->pages[page].pixels.data();
}

//======================================================================
// 矩形リスト
//======================================================================

void TextBlock::quads(const GlyphAtlas &atlas, int count,
                               std::vector<GlyphQuad> &out) const
{
  out.clear();
  const Impl &im = *impl_;
  const auto &cells = atlas.impl_->cells;
  out.reserve(im.glyphs.size());
  int displayIndex = 0;
  for (const auto &rec : im.glyphs) {
    if (count >= 0 && rec.ordinal >= count)
      continue;
    auto it = cells.find(rec.key);
    if (it == cells.end() || it->second.page < 0)
      continue;
    const auto &c = it->second;
    GlyphQuad q;
    q.page = c.page;
    q.srcX = c.x;
    q.srcY = c.y;
    q.srcW = c.w;
    q.srcH = c.h;
    q.dstX = rec.penX * im.textScale + c.offX / im.renderScale;
    q.dstY = rec.penY * im.textScale + c.offY / im.renderScale;
    q.dstW = c.w / im.renderScale;
    q.dstH = c.h / im.renderScale;
    q.displayIndex = displayIndex++;
    q.charIndex = rec.ordinal;
    q.delayMs = im.ordinalDelay.empty() ? -1 : im.ordinalDelay[rec.ordinal];
    out.push_back(q);
  }
}

} // namespace richtext
