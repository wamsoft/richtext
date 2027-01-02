/**
 * 描画用コアの行送り・倍率・寸法・行の情報と、共有インターフェース (TextService.h) のテスト
 *
 *   test_service <フォント> [カラー絵文字フォント] [アラビア文字のフォント] [太さの軸を持つ可変フォント]
 *
 * フォントは日本語とアルファベットを持つもの。
 */

#include "richtext/TextServiceProvider.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <cstdlib>
#include <new>

using namespace richtext;

namespace {

/// largeSize 以上の確保の回数（0 なら数えない）
size_t largeSize = 0;
int largeCount = 0;

} // namespace

void* operator new(size_t size) {
    if (largeSize && size >= largeSize) ++largeCount;
    if (void* p = std::malloc(size ? size : 1)) return p;
    throw std::bad_alloc();
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, size_t) noexcept { std::free(p); }

namespace {

int failures = 0;

void check(bool ok, const char* what, double a = 0, double b = 0) {
    if (ok) return;
    ++failures;
    std::printf("FAILED: %s (%g / %g)\n", what, a, b);
}

void near(double a, double b, double tolerance, const char* what) {
    check(std::abs(a - b) <= tolerance, what, a, b);
}

FontBytes loadFile(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return nullptr;
    return std::make_shared<std::vector<uint8_t>>(std::istreambuf_iterator<char>(f),
                                                  std::istreambuf_iterator<char>());
}

TextBlock::Params makeParams(float size) {
    TextBlock::Params p;
    p.width = 300;
    p.height = 200;
    p.locale = "ja_JP";
    BlockStyle s;
    s.fontSize = size;
    s.draw.push_back({BlockDraw::Stroke, 0xFF203060, 0, 0, 4});
    s.draw.push_back({BlockDraw::Fill, 0xFFFFFFFF, 0, 0, 0});
    p.styles["default"] = s;
    return p;
}

std::vector<GlyphQuad> quadsOf(const TextBlock& b, GlyphAtlas& atlas) {
    std::vector<GlyphQuad> q;
    check(atlas.add(b), "atlas.add");
    b.quads(atlas, -1, q);
    return q;
}

bool samePixels(const GlyphAtlas& a, const GlyphQuad& p, const GlyphAtlas& b, const GlyphQuad& q) {
    if (p.srcW != q.srcW || p.srcH != q.srcH) return false;
    for (int y = 0; y < p.srcH; ++y) {
        if (std::memcmp(a.pagePixels(p.page) + (p.srcY + y) * a.pageSize() + p.srcX,
                        b.pagePixels(q.page) + (q.srcY + y) * b.pageSize() + q.srcX, p.srcW * 4)) return false;
    }
    return true;
}

const char* const TEXT = "こんにちは、世界。Hello world. <ruby text='かんじ'>漢字</ruby>と"
                         "<font size=40>大きい</font>字、<u>下線</u>\n二つ目の段落。";

void testFractionalSize(const std::shared_ptr<FontSet>& fonts, bool emoji) {
    for (const char* text : {"Hamburgefonstiv", "漢字かな", "🙂🎉"}) {
        if (!emoji && text == std::string("🙂🎉")) continue;
        auto width = [&](float size) {
            TextBlock b(fonts);
            auto p = makeParams(size);
            p.mode = TextBlock::Line;
            check(b.build(text, p) && b.lines().size() == 1, "build");
            return b.lines().empty() ? 0.0f : b.lines()[0].advance;
        };
        // 送り幅は大きさに比例する（整数に丸めると 14.5 は 15 と同じになる）
        const float w14 = width(14), w15 = width(15), w145 = width(14.5f);
        near(w145, (w14 + w15) / 2, 0.15, "advance of a fractional size");
        near(width(100.25f), width(100) * 1.0025f, 0.5, "advance of a fractional size (large)");
        near(width(15.00001f), w15, 1e-4, "almost integral size");
    }
    if (emoji) {
        auto cell = [&](float size) {
            TextBlock b(fonts);
            auto p = makeParams(size);
            GlyphAtlas atlas;
            check(b.build("🙂", p), "build");
            const auto q = quadsOf(b, atlas);
            return q.empty() ? 0 : q[0].srcW;
        };
        check(cell(60.5f) >= cell(60) && cell(60.5f) <= cell(61), "emoji of a fractional size");
    }
}

void testLines(const std::shared_ptr<FontSet>& fonts) {
    auto p = makeParams(20);
    TextBlock b(fonts);
    check(b.build(TEXT, p), "build");
    const auto base = b.lines();
    check(base.size() >= 3, "line count", double(base.size()));
    check(base.front().charBegin == 0 && base.back().charEnd == b.charCount(), "line range");
    for (size_t i = 1; i < base.size(); ++i) check(base[i].charBegin == base[i - 1].charEnd, "line ranges are contiguous");

    // 行送り: 大きい字の行でも一定で、1 行目は動かない
    p.linePitch = 30;
    p.lineSpacing = 99;
    p.alignBasis = TextBlock::AlignAdvance;
    check(b.build(TEXT, p), "build");
    check(b.lines().size() == base.size(), "line pitch does not change breaks");
    for (size_t i = 0; i < b.lines().size(); ++i) {
        near(b.lines()[i].baselineY, base[0].baselineY + 30.0 * i, 0.01, "line pitch");
    }
    // 縦揃えは行送りで決まる高さを使う
    const float h = b.textHeight(), y0 = b.lines()[0].baselineY;
    p.vAlign = TextBlock::AlignBottom;
    check(b.build(TEXT, p), "build");
    near(b.lines()[0].baselineY, y0 + p.height - h, 0.01, "bottom alignment with line pitch");
    p.linePitch = -5;
    p.lineSpacing = 0;
    p.vAlign = TextBlock::AlignTop;
    check(b.build(TEXT, p), "build");
    near(b.lines()[1].baselineY, base[1].baselineY, 0.001, "negative line pitch is ignored");

    // 縦書きは列送りになり、行は返さない
    auto v = makeParams(20);
    v.writingMode = 1;
    v.height = 60;
    v.linePitch = 50;
    GlyphAtlas atlas;
    check(b.build("一二三四五六七八九", v) && b.lines().empty(), "vertical");
    const auto q = quadsOf(b, atlas);
    check(q.size() == 9, "vertical glyphs", double(q.size()));
    bool found = false;
    for (const auto& a : q) for (const auto& c : q) {
        const float d = (a.dstX + a.dstW / 2) - (c.dstX + c.dstW / 2);
        if (std::abs(d - 50) < 6) found = true;
        check(std::abs(d) < 6 || std::abs(d) > 44, "column pitch", d);
    }
    check(found, "column pitch");
}

void testAlign(const std::shared_ptr<FontSet>& fonts) {
    auto p = makeParams(20);
    p.mode = TextBlock::Line;
    p.alignBasis = TextBlock::AlignAdvance;
    TextBlock b(fonts);
    const char* text = "長いほうの行\nVA";
    for (int align = 0; align < 3; ++align) {
        p.hAlign = align;
        check(b.build(text, p) && b.lines().size() == 2, "build");
        for (const auto& l : b.lines()) near(l.left, (p.width - l.advance) * align / 2, 0.01, "advance alignment");
        near(b.textWidth(), std::max(b.lines()[0].advance, b.lines()[1].advance), 0.01, "text width");
        GlyphAtlas atlas;
        for (const auto& q : quadsOf(b, atlas)) {
            const auto& l = b.lines()[q.charIndex >= b.lines()[1].charBegin ? 1 : 0];
            check(q.dstX > l.left - 8 && q.dstX + q.dstW < l.left + l.advance + 8, "glyph in its line", q.dstX, l.left);
        }
    }
}

/// 1 行モードの送り幅揃えでは、行の両端の字間を除く
void testLetterSpacing(const std::shared_ptr<FontSet>& fonts) {
    auto p = makeParams(20);
    p.mode = TextBlock::Line;
    p.alignBasis = TextBlock::AlignAdvance;
    TextBlock b(fonts);
    struct Edge { float first, last, left, advance, width; };
    auto edges = [&](const std::string& text, float spacing, int align) {
        p.styles["default"].letterSpacing = spacing;
        p.hAlign = align;
        check(b.build(text, p) && b.lines().size() == 1, "build");
        GlyphAtlas atlas;
        const auto q = quadsOf(b, atlas);
        check(!q.empty(), "glyphs");
        return Edge{q.front().dstX, q.back().dstX + q.back().dstW, b.lines()[0].left, b.lines()[0].advance, b.textWidth()};
    };
    for (const char* text : {"あいうえお", "VAWA", "「字間」"}) {
        const int n = std::string(text) == "VAWA" ? 4 : std::string(text) == "「字間」" ? 4 : 5;
        for (float spacing : {0.1f, 0.2f, -0.05f}) {
            const Edge l0 = edges(text, 0, 0), l = edges(text, spacing, 0);
            near(l.first, l0.first, 0.01, "letter spacing keeps the first glyph");
            near(l.advance, l0.advance + 20 * spacing * (n - 1), 0.05, "letter spacing between glyphs only");
            near(l.width, l.advance, 0.01, "text width with letter spacing");
            near(l.left, 0, 0.01, "line left with letter spacing");
            const Edge r0 = edges(text, 0, 2), r = edges(text, spacing, 2);
            near(r.last, r0.last, 0.05, "letter spacing keeps the right edge");
            const Edge c = edges(text, spacing, 1);
            near(c.left + c.advance / 2, p.width / 2, 0.01, "centered");
        }
    }
    // 行末の空白は含む。その後ろの字間は含まない
    const float space0 = edges("字 ", 0, 0).advance - edges("字", 0, 0).advance;
    near(edges("字 ", 0.2f, 0).advance, edges("字", 0, 0).advance + space0 + 4, 0.05, "trailing space");
    // 両端で字間が違うとき
    p.styles["default"].fontSize = 20;
    const float mixed0 = edges("字<font size=40>字</font>", 0, 0).advance;
    near(edges("字<font size=40>字</font>", 0.1f, 0).advance, mixed0 + 1 + 2, 0.05, "mixed sizes");
    // 送り幅だけを測っても同じ
    const Edge drawn = edges("測る字間", 0.2f, 0);
    p.measureOnly = true;
    check(b.build("測る字間", p), "build");
    near(b.textWidth(), drawn.width, 0.001, "measure only with letter spacing");
}

/// 字間の付かない文字体系。フォントはアラビア文字を持つもの
void testArabicSpacing(const std::shared_ptr<FontSet>& fonts) {
    auto p = makeParams(20);
    p.mode = TextBlock::Line;
    p.alignBasis = TextBlock::AlignAdvance;
    TextBlock b(fonts);
    auto width = [&](const char* text, float spacing) {
        p.styles["default"].letterSpacing = spacing;
        check(b.build(text, p), "build");
        return b.textWidth();
    };
    near(width("مرحبا", 0.5f), width("مرحبا", 0), 0.05, "no letter spacing in Arabic");
    near(width("مرحبا.", 0.5f), width("مرحبا.", 0), 0.05, "punctuation follows Arabic");
    // 空白には付く: 空白の前後の 2 つ半分ずつ
    near(width("مرحبا مرحبا", 0.5f), width("مرحبا مرحبا", 0) + 10, 0.05, "space between Arabic words");
}

/// 1 つの文章を、塗りと縁取りで描いた画素
std::vector<uint32_t> render(const std::shared_ptr<FontSet>& fonts, const char* text, int weight, int join) {
    auto p = makeParams(48);
    auto& s = p.styles["default"];
    s.fontWeight = weight;
    s.draw[0].width = 10;
    if (join >= 0) s.draw[0].join = join;
    TextBlock b(fonts);
    check(b.build(text, p), "build");
    GlyphAtlas atlas;
    std::vector<uint32_t> out;
    for (const auto& q : quadsOf(b, atlas)) {
        out.push_back(q.srcW);
        out.push_back(q.srcH);
        for (int y = 0; y < q.srcH; ++y) {
            auto* row = reinterpret_cast<const uint32_t*>(atlas.pagePixels(q.page)) + size_t(q.srcY + y) * atlas.pageSize() + q.srcX;
            out.insert(out.end(), row, row + q.srcW);
        }
    }
    check(out.size() > 100, "pixels");
    return out;
}

/// 和文と欧文の間の空き
void testAutoSpace(const std::shared_ptr<FontSet>& fonts) {
    auto p = makeParams(100);
    p.mode = TextBlock::Line;
    p.alignBasis = TextBlock::AlignAdvance;
    TextBlock b(fonts);
    auto gap = [&](const std::string& text) {
        p.autoSpace = 0;
        check(b.build(text, p), "build");
        const float w = b.textWidth();
        const int count = b.charCount();
        p.autoSpace = 0.25f;
        check(b.build(text, p) && b.charCount() == count, "auto space adds no characters");
        return b.textWidth() - w;
    };
    for (const char* text : {"漢A", "A漢", "漢1", "1漢", "漢(", ")漢", "漢%", "%漢", "漢-", "漢/", "/漢", "漢é", "é漢", "かA", "Aか", "アA",
                             "ーA", "漢e\u0301", "e\u0301漢", "<color value=0xFFFF0000>漢</color>A", "漢<color value=0xFFFF0000>A</color>"}) {
        near(gap(text), 25, 0.05, text);
    }
    for (const char* text : {"漢α", "漢ア", "漢Ａ", "、A", "。A", "」A", "A「", "漢 A", "A 漢", "漢　A", "AB", "漢字", "漢", "A", "・A", "漢\nA"}) {
        near(gap(text), 0, 0.001, text);
    }
    near(gap("漢A字B"), 75, 0.05, "three gaps");
    near(gap("<font size=48>永</font><font size=32>A</font>"), 12, 0.05, "the CJK side decides the size");
    near(gap("<font size=32>A</font><font size=48>永</font>"), 12, 0.05, "the CJK side decides the size");
    p.styles["default"].fontWidth = 80;
    near(gap("漢A"), 20, 0.05, "auto space with condensed text");
    p.styles["default"].fontWidth = 100;
    p.styles["default"].letterSpacing = 0.2f;
    near(gap("漢A"), 25, 0.05, "auto space with letter spacing");
    p.styles["default"].letterSpacing = 0;
    p.textScale = 0.5f;
    near(gap("漢A"), 12.5, 0.05, "auto space with text scale");
    p.textScale = 1;

    // 文字の位置。ずれるのは空きより後ろだけで、番号と並びは変わらない
    for (const char* text : {"漢字AB漢", "漢<color value=0xFFFF0000>字A</color>B漢", "<u>漢字</u>AB漢"}) {
        GlyphAtlas a0, a1;
        p.autoSpace = 0;
        check(b.build(text, p), "build");
        const auto q0 = quadsOf(b, a0);
        p.autoSpace = 0.25f;
        check(b.build(text, p), "build");
        const auto q1 = quadsOf(b, a1);
        check(q0.size() == 5 && q1.size() == 5, "glyph count");
        const float shift[] = {0, 0, 25, 25, 50};
        for (size_t i = 0; i < q0.size() && i < q1.size(); ++i) {
            near(q1[i].dstX - q0[i].dstX, shift[i], 0.05, "glyph shift");
            check(q0[i].charIndex == q1[i].charIndex, "glyph order");
        }
    }

    // 改行: 行末と行頭の空きは数えない
    auto box = makeParams(20);
    box.alignBasis = TextBlock::AlignAdvance;
    box.autoSpace = 0.25f;
    for (int strategy = 0; strategy < 3; ++strategy) {
        box.breakStrategy = strategy;
        box.width = 100.01f;
        check(b.build("漢字漢字漢ABC", box) && b.lines().size() == 2, "a full line before Latin", strategy, double(b.lines().size()));
        const bool balanced = strategy == 2;     // 行の長さをそろえるので、手前で折り返してよい
        check(balanced || b.lines()[0].charEnd == 5, "break position", strategy, b.lines()[0].charEnd);
        near(b.lines()[0].advance, 20.0 * b.lines()[0].charEnd, 0.05, "no space at the end of a line");
        check(b.build("ABC", box), "build");
        const float abc = b.textWidth();
        check(b.build("漢字漢字漢ABC", box), "build");
        if (!balanced) near(b.lines()[1].advance, abc, 0.05, "no space at the start of a line");
        // 空きの分だけ入らなくなるときは折り返す
        box.width = 40 + abc + 4;
        check(b.build("漢字ABC", box) && b.lines().size() == 2, "the space counts inside a line");
        box.width = 40 + abc + 5.1f;
        check(b.build("漢字ABC", box) && b.lines().size() == 1, "fits with the space");
        near(b.lines()[0].advance, 40 + abc + 5, 0.05, "advance with the space");
        // 枠より文字が大きくても、空の行はできない
        box.width = 5;
        check(b.build("漢A字", box), "build");
        for (const auto& l : b.lines()) check(l.charEnd > l.charBegin, "no empty line");
        check(b.lines().size() == 3, "narrow box", double(b.lines().size()));
        // 段落・書式の境目・折り返せない位置が混ざっていても、行の範囲はつながる
        for (float width = 20; width < 200; width += 7) {
            box.width = width;
            check(b.build("二〇二七年1月の売上は前年比120%で、<font size=30>ABC株式会社</font>の(速報)です。\n次のPageへe\u0301漢", box), "build");
            int at = 0;
            for (const auto& l : b.lines()) {
                check(l.charBegin == at, "contiguous lines", width);
                at = l.charEnd;
                check(l.advance <= width + 0.05f || l.charEnd - l.charBegin <= 2, "line fits", width, l.advance);
            }
            check(at == b.charCount(), "all characters", width);
        }
    }
}

void testStrokeJoin(const std::shared_ptr<FontSet>& fonts) {
    const auto unset = render(fonts, "VA", 400, -1), miter = render(fonts, "VA", 400, BlockDraw::Miter);
    const auto round = render(fonts, "VA", 400, BlockDraw::Round), bevel = render(fonts, "VA", 400, BlockDraw::Bevel);
    check(unset == miter, "miter is the default join");
    check(round != miter && bevel != miter && round != bevel, "stroke joins differ");
}

/// メモリ上のフォントの太さ違い。複製は 1 つだけ
void testFontDataStyle(const char* file) {
    const auto bytes = loadFile(file);
    check(bytes && !bytes->empty(), "font file");
    if (!bytes) return;
    auto byPath = FontSet::create(), byData = FontSet::create();
    byPath->setLoader(loadFile);
    for (auto& f : {byPath, byData}) f->setDefaultChain({"f"});
    largeSize = bytes->size();
    largeCount = 0;
    for (int w : {400, 700}) check(byData->addFontStyle("f", bytes->data(), bytes->size(), 0, w, false), "register data");
    check(largeCount == 1, "one copy for all weights", largeCount);
    largeSize = 0;
    for (int w : {400, 700}) check(byPath->addFontStyle("f", file, 0, w, false), "register path");
    for (int w : {400, 700}) check(render(byData, "VA", w, -1) == render(byPath, "VA", w, -1), "data and path agree", w);
    check(!byData->addFontStyle("f", nullptr, 0, 0, 400, false), "no data");
    check(!byData->addFontStyle("f", "abc", 3, 0, 400, false), "broken data");
    check(render(byData, "VA", 700, -1) == render(byPath, "VA", 700, -1), "failure keeps the fonts");
    // 消したら複製も残らず、登録し直せる
    check(byData->removeFont("f"), "remove");
    check(byData->addFontStyle("f", bytes, 0, 700, false), "register shared bytes");
    check(render(byData, "VA", 700, -1) == render(byPath, "VA", 700, -1), "shared bytes");
}

void testFontStyle(const char* path, const char* variable) {
    auto make = [](const char* file, std::vector<int> weights) {
        auto f = FontSet::create();
        f->setLoader(loadFile);
        f->setDefaultChain({"f"});
        for (int w : weights) check(w ? f->addFontStyle("f", file, 0, w, false) : f->addFont("f", file), "register");
        return f;
    };
    // 固定のフォント: 指定の太さのものとして扱うので、擬似太字が重ならない
    const auto plain = render(make(path, {0}), "VA", 400, -1);
    check(render(make(path, {0}), "VA", 700, -1) != plain, "synthetic bold");
    check(render(make(path, {700}), "VA", 700, -1) == plain, "no synthetic bold on a bold font");
    auto fonts = make(path, {0, 700});
    const auto revision = fonts->revision();
    check(!fonts->addFontStyle("f", "no such file", 0, 700, false) && fonts->revision() == revision, "failure keeps the fonts");
    check(render(fonts, "VA", 700, -1) == plain, "styles accumulate under a name");
    check(fonts->addFont("f", path) && render(fonts, "VA", 700, -1) != plain, "addFont replaces all styles");
    if (!variable) return;

    // 可変フォント: 太さごとに字の形が変わる
    const auto w400 = render(make(variable, {400}), "VA", 400, -1), w700 = render(make(variable, {700}), "VA", 700, -1);
    check(w400 != w700, "variable weights differ");
    check(render(make(variable, {0}), "VA", 400, -1) != w400, "addFont keeps the default axes");
    for (const auto& order : {std::vector<int>{400, 700}, std::vector<int>{700, 400}, std::vector<int>{400, 700, 400, 700}}) {
        auto f = make(variable, order);
        check(render(f, "VA", 400, -1) == w400, "select regular");
        check(render(f, "VA", 700, -1) == w700, "select bold");
        check(render(f, "VA", 400, -1) == w400, "select regular again");
    }
}

void testScale(const std::shared_ptr<FontSet>& fonts) {
    auto p = makeParams(20);
    GlyphAtlas a1, a2, a3;
    TextBlock one(fonts), two(fonts);
    check(one.build(TEXT, p), "build");
    const auto q1 = quadsOf(one, a1);

    // 画像だけ 2 倍。行も位置も変わらない
    p.renderScale = 2;
    check(two.build(TEXT, p), "build");
    const auto q2 = quadsOf(two, a2);
    check(q1.size() == q2.size() && one.lines().size() == two.lines().size(), "render scale keeps the layout");
    near(two.textWidth(), one.textWidth(), 0.001, "render scale keeps the size");
    for (size_t i = 0; i < std::min(q1.size(), q2.size()); ++i) {
        near(q2[i].dstX, q1[i].dstX, 1.6, "render scale x");
        near(q2[i].dstY, q1[i].dstY, 1.6, "render scale y");
        near(q2[i].dstW * 2, q2[i].srcW, 0.001, "dstW = srcW / renderScale");
        near(q1[i].dstW, q1[i].srcW, 0.001, "dstW = srcW");
        near(q2[i].dstW, q1[i].dstW, 3.1, "render scale width");
    }

    // 枠と文字と縁取りを 2 倍にして組んだものと、画素が一致する
    auto big = makeParams(40);
    big.styles["default"].draw[0].width = 8;
    TextBlock b(fonts);
    auto small = makeParams(20);
    small.renderScale = 2;
    a2 = GlyphAtlas();
    check(b.build("漢字 AV", big) && two.build("漢字 AV", small), "build");
    const auto qb = quadsOf(b, a3), qs = quadsOf(two, a2);
    check(qb.size() == qs.size() && !qb.empty(), "scaled glyph count");
    for (size_t i = 0; i < std::min(qb.size(), qs.size()); ++i) {
        check(samePixels(a3, qb[i], a2, qs[i]), "scaled pixels");
        near(qs[i].dstX * 2, qb[i].dstX, 0.1, "scaled position");
    }

    // 文字の倍率: タグの中の大きさにも掛かり、枠は変わらない
    auto half = makeParams(20);
    half.textScale = 0.5f;
    half.linePitch = 30;
    auto ref = makeParams(10);
    ref.styles["default"].draw[0].width = 2;
    ref.linePitch = 15;
    check(one.build("あいう<font size=40>大きい</font>文字をたくさん並べて折り返しを起こさせるための文章です。まだ続きます。", half) &&
          two.build("あいう<font size=20>大きい</font>文字をたくさん並べて折り返しを起こさせるための文章です。まだ続きます。", ref), "build");
    check(one.lines().size() == two.lines().size(), "text scale breaks", double(one.lines().size()), double(two.lines().size()));
    for (size_t i = 0; i < std::min(one.lines().size(), two.lines().size()); ++i) {
        near(one.lines()[i].baselineY, two.lines()[i].baselineY, 0.1, "text scale baseline");
        near(one.lines()[i].advance, two.lines()[i].advance, 0.5, "text scale advance");
        check(one.lines()[i].charEnd == two.lines()[i].charEnd, "text scale range");
    }
    GlyphAtlas a4, a5;
    const auto qh = quadsOf(one, a4), qr = quadsOf(two, a5);
    check(qh.size() == qr.size(), "text scale glyphs");
    for (size_t i = 0; i < std::min(qh.size(), qr.size()); ++i) check(samePixels(a4, qh[i], a5, qr[i]), "text scale pixels");

    // 0 や負の倍率は 1 とみなす
    auto bad = makeParams(20);
    bad.renderScale = 0;
    bad.textScale = -1;
    check(two.build(TEXT, bad), "build");
    a2 = GlyphAtlas();
    check(quadsOf(two, a2).size() == q1.size(), "invalid scale");
}

void testMeasure(const std::shared_ptr<FontSet>& fonts) {
    for (int mode = 0; mode < 2; ++mode) {
        auto p = makeParams(20);
        p.mode = mode;
        p.alignBasis = TextBlock::AlignAdvance;
        p.hAlign = TextBlock::AlignCenter;
        p.textScale = 0.8f;
        TextBlock real(fonts), measured(fonts);
        check(real.build(TEXT, p), "build");
        p.measureOnly = true;
        check(measured.build(TEXT, p), "measure");
        GlyphAtlas atlas;
        check(quadsOf(measured, atlas).empty() && atlas.pageCount() == 0, "measure makes no image");
        check(measured.charCount() == real.charCount(), "measure char count");
        near(measured.textWidth(), real.textWidth(), 0, "measure width");
        near(measured.textHeight(), real.textHeight(), 0, "measure height");
        check(measured.lines().size() == real.lines().size(), "measure lines");
        for (size_t i = 0; i < std::min(measured.lines().size(), real.lines().size()); ++i) {
            check(!std::memcmp(&measured.lines()[i], &real.lines()[i], sizeof(BlockLine)), "measure line");
        }
    }
}

//------------------------------------------------------------------------------
// 共有インターフェース。描画用コアを直接使った結果と比べる
//------------------------------------------------------------------------------

namespace sv = service;

sv::Str str(const char* s) { return sv::makeStr(s, std::strlen(s)); }

struct Quads final : sv::QuadSink {
    std::vector<sv::Quad> list;
    void RT_CALL quads(const sv::Quad* q, uint32_t n) override { list.assign(q, q + n); }
};
struct Lines final : sv::LineSink {
    std::vector<sv::Line> list;
    void RT_CALL lines(const sv::Line* l, uint32_t n) override { list.assign(l, l + n); }
};
struct Upload final : sv::UploadSink {
    int count = 0;
    void RT_CALL upload(int32_t, int32_t, int32_t, int32_t, int32_t, const uint32_t* argb, int32_t pitch) override {
        check(argb && pitch == 1024 * 4, "upload");
        ++count;
    }
};
struct Vars final : sv::Eval {
    int32_t RT_CALL eval(sv::Str name, sv::TextSink& out) override {
        if (std::string(name.data, name.size) != "player") return 0;
        out.set(str("アリス"));
        return 1;
    }
};

/// 末尾に項目が増えた将来の版を真似る
struct LongStyle : sv::Style { int32_t added[3]; };

void testService(const std::string& fontPath, const std::shared_ptr<FontSet>& fonts) {
    TextServiceOptions options;
    options.loader = loadFile;
    auto service = createTextService(options);
    check(service->version() == sv::VERSION, "version");
    check(service->flags() == (sv::FLAG_THREAD_SAFE | sv::FLAG_FONT_DATA), "flags");

    sv::FontSet* set = service->createFontSet();
    const uint32_t rev = set->revision();
    check(set->addFont(str("main"), str(fontPath.c_str()), 0) == 1, "addFont");
    check(set->addFont(str("none"), str("no such file"), 0) == 0, "addFont (missing)");
    check(set->revision() != rev, "revision");
    const sv::Str chain[] = {str("main")};
    set->setDefaultChain(chain, 1);

    const sv::Draw draws[] = {{sv::DRAW_STROKE, 0xFF203060, 0, 0, 4, sv::JOIN_MITER}, {sv::DRAW_FILL, 0xFFFFFFFF, 0, 0, 0, 0}};
    LongStyle styles[2];
    for (auto& s : styles) {
        sv::initStyle(s);
        s.structSize = sizeof(LongStyle);
        s.draws = draws;
        s.drawCount = 2;
    }
    styles[0].fontSize = 20;
    styles[1].fontSize = 31;
    styles[1].name = str("em");
    sv::Params p;
    sv::initParams(p);
    p.width = 300;
    p.height = 200;
    p.locale = str("ja_JP");
    p.styles = styles;
    p.styleCount = 2;
    p.renderScale = 1.5f;

    const char* text = "<eval name='player'/>は<style name='em'>強調</style>する<eval name='x' alt='別'/>";
    auto core = makeParams(20);
    core.styles["em"] = core.styles["default"];
    core.styles["em"].fontSize = 31;
    core.renderScale = 1.5f;
    TextBlock direct(fonts);
    GlyphAtlas directAtlas(1024, 8);
    check(direct.build(text, core, [](const std::string& n, std::string& o) { o = "アリス"; return n == "player"; }), "build");
    const auto expected = quadsOf(direct, directAtlas);

    sv::Block* block = service->createBlock(*set);
    sv::Atlas* atlas = service->createAtlas(1024, 8);
    Vars vars;
    check(block->build(str(text), p, &vars) == 1, "service build");
    check(block->fontRevision() == set->revision(), "service font revision");
    set->release();     // Block が残っていても先に返してよい
    check(block->charCount() == direct.charCount() && block->charCount() == 9, "service char count", block->charCount());
    check(atlas->add(*block) == 1, "service add");
    Upload upload;
    atlas->commit(upload);
    check(upload.count == 1 && atlas->pageCount() == 1 && atlas->pageSize() == 1024, "service commit");
    Quads quads;
    atlas->quads(*block, -1, quads);
    check(quads.list.size() == expected.size() && !expected.empty(), "service quads");
    for (size_t i = 0; i < std::min(quads.list.size(), expected.size()); ++i) {
        const auto& a = quads.list[i];
        const auto& b = expected[i];
        check(a.srcX == b.srcX && a.srcY == b.srcY && a.srcW == b.srcW && a.srcH == b.srcH && a.dstX == b.dstX &&
              a.dstY == b.dstY && a.dstW == b.dstW && a.dstH == b.dstH && a.charIndex == b.charIndex &&
              a.displayIndex == b.displayIndex && a.delayMs == b.delayMs, "service quad");
    }
    check(!std::memcmp(atlas->pagePixels(0), directAtlas.pagePixels(0), 1024 * 1024 * 4), "service pixels");
    Lines lines;
    block->lines(lines);
    check(lines.list.size() == direct.lines().size() && !lines.list.empty() &&
          lines.list[0].advance == direct.lines()[0].advance, "service lines");

    // 追加の項目を知らない、短い Params でも組める
    p.structSize = static_cast<uint32_t>(offsetof(sv::Params, alignBasis));
    p.renderScale = -100;
    p.measureOnly = 1;
    check(block->build(str(text), p, nullptr) == 1, "short params");
    atlas->clear();
    check(atlas->add(*block) == 1, "service add");
    atlas->quads(*block, -1, quads);
    check(!quads.list.empty() && quads.list[0].dstW == quads.list[0].srcW, "short params use the defaults");
    block->release();
    atlas->release();

    // 既にある組を指すもの。返しても登録は残る
    options = TextServiceOptions();
    options.sharedFonts = fonts;
    options.threadSafe = false;
    auto shared = createTextService(options);
    check(shared->flags() == sv::FLAG_FONT_DATA, "shared flags");
    set = shared->createFontSet();
    check(set->revision() == fonts->revision(), "shared fonts");
    set->release();
    check(direct.build("残っている", core) && direct.charCount() == 5, "shared fonts remain");
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::printf("usage: test_service <font> [color emoji font] [Arabic font] [variable font]\n");
        return 2;
    }
    auto fonts = FontSet::create();
    if (!fonts->addFont("main", loadFile(argv[1]))) {
        std::printf("cannot load %s\n", argv[1]);
        return 2;
    }
    const bool emoji = argc > 2 && fonts->addFont("emoji", loadFile(argv[2]));
    fonts->setDefaultChain(emoji ? std::vector<std::string>{"main", "emoji"} : std::vector<std::string>{"main"});

    testFractionalSize(fonts, emoji);
    testLines(fonts);
    testLetterSpacing(fonts);
    if (argc > 3) {
        auto arabic = FontSet::create();
        check(arabic->addFont("arabic", loadFile(argv[3])), "arabic font");
        arabic->setDefaultChain({"arabic"});
        testArabicSpacing(arabic);
    }
    testAutoSpace(fonts);
    testStrokeJoin(fonts);
    testFontStyle(argv[1], argc > 4 ? argv[4] : nullptr);
    testFontDataStyle(argv[1]);
    if (argc > 4) testFontDataStyle(argv[4]);
    testAlign(fonts);
    testScale(fonts);
    testMeasure(fonts);
    testService(argv[1], fonts);
    std::printf("%s: %d failures\n", failures ? "NG" : "OK", failures);
    return failures ? 1 : 0;
}
