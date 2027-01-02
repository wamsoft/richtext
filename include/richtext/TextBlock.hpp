#ifndef RICHTEXT_TEXT_BLOCK_HPP
#define RICHTEXT_TEXT_BLOCK_HPP

/**
 * 描画用コア（CMake ターゲット richtext_atlas）
 *
 * タグ付きテキストを組み、描画 API に依存しない形で渡す。
 *   FontSet    : フォントの組
 *   TextBlock  : 文章 1 つぶんの組版と文字セルの画像
 *   GlyphAtlas : 文字セルを詰めたページ画像
 *   GlyphQuad  : 文字ごとの矩形（ページのどこを、どこへ置くか）
 * 利用側はページをテクスチャにし、矩形を四角形として描くだけでよい。
 *
 * このヘッダは標準 C++ だけで閉じている（minikin などのヘッダを含まない）。
 *
 * スレッド
 *   - FontSet の関数は、どのスレッドからでも同時に呼んでよい。
 *   - TextBlock は、別々のものなら同時に build() できる。1 つの TextBlock を
 *     複数のスレッドから同時に触らないこと（const の関数だけなら同時でよい）。
 *   - GlyphAtlas も 1 つを同時に触らないこと。渡す TextBlock は変更中でないこと。
 *   - コールバックは、呼び出した関数と同じスレッドで、ロックを持たずに呼ばれる。
 */

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace richtext {

class GlyphAtlas;
class FontBackend;

//------------------------------------------------------------------------------
// フォント
//------------------------------------------------------------------------------

/// フォントのバイト列。登録後に中身を書き換えないこと
using FontBytes = std::shared_ptr<std::vector<uint8_t>>;

/// パス → バイト列のローダ。読めなければ nullptr
using FontByteLoader = std::function<FontBytes(const std::string& path)>;

/**
 * フォントの組
 *
 * 機構ごとに作っても、1 つを shared_ptr で共有してもよい。組が違えば名前は衝突せず、
 * 片方を破棄しても他方には影響しない。ライブラリ自身はファイルを読まない。
 *
 * 組版の途中で登録・解除しても、その組版は始めたときの登録内容で最後まで進む。
 */
class FontSet {
public:
    static std::shared_ptr<FontSet> create();
    /// フォントの実体をホストの機構 (FontBackend.hpp) から取る組。addFont の path は openFace の key
    /// になる。メモリ上のフォントは登録できない。スレッドの制約はその機構に従う
    static std::shared_ptr<FontSet> create(std::shared_ptr<FontBackend> backend);
    ~FontSet();

    FontSet(const FontSet&) = delete;
    FontSet& operator=(const FontSet&) = delete;

    /// addFont(name, path) で使うローダ
    void setLoader(FontByteLoader loader);

    /// 名前を付けて登録する。同じ名前があれば置き換える。faceIndex は TTC / OTC 用
    bool addFont(const std::string& name, const std::string& path, int faceIndex = 0);
    /// メモリ上のフォントを登録する。複製せず共有するので、同じものを複数の組に渡せる
    bool addFont(const std::string& name, FontBytes bytes, int faceIndex = 0);
    /// メモリ上のフォントを複製して登録する。同じ内容を登録済みなら、複製せずそれを共有する
    bool addFont(const std::string& name, const void* data, size_t size, int faceIndex = 0);
    /// 太さと斜体を指定して登録する。同じ名前に重ねて登録でき、BlockStyle の fontWeight / italic に近い
    /// ものが選ばれる。addFont は太さ 400 の斜体でないものとして登録し、同じ名前の登録をすべて置き換える。
    /// 可変フォントなら軸を合わせる。そうでなければ、フォントをそのまま指定の太さ・斜体のものとして扱う
    bool addFontStyle(const std::string& name, const std::string& path, int faceIndex, int weight, bool italic);
    /// 同じく、メモリ上のフォントを共有して登録する
    bool addFontStyle(const std::string& name, FontBytes bytes, int faceIndex, int weight, bool italic);
    /// 同じく、メモリ上のフォントを複製して登録する。同じ内容を登録済みなら、複製せずそれを共有する
    bool addFontStyle(const std::string& name, const void* data, size_t size, int faceIndex, int weight, bool italic);
    /// その名前の登録をすべて消す
    bool removeFont(const std::string& name);

    /// フォント名の並び（先にあるものを優先）に名前を付ける。<font face='名前'> からも引ける
    bool addCollection(const std::string& name, const std::vector<std::string>& fontNames);

    /// TextBlock::Params::fontChain が空のときに使う並び
    void setDefaultChain(const std::vector<std::string>& names);
    std::vector<std::string> defaultChain() const;

    /// 登録内容の世代。変わっていたら、組み直しとアトラスの作り直しが要る
    uint32_t revision() const;

    /// すべて解除する
    void clear();

    /// ロケール名（"ja_JP" 等）の番号。空なら 0
    static uint32_t localeId(const std::string& locale);

private:
    friend class TextBlock;
    explicit FontSet(std::shared_ptr<FontBackend> backend);
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

//------------------------------------------------------------------------------
// スタイル
//------------------------------------------------------------------------------

/// 描画 1 層（塗り / 縁取り）
struct BlockDraw {
    enum Type { Fill = 0, Stroke = 1 };
    enum Join { Miter = 0, Round = 1, Bevel = 2 };
    int type = Fill;
    uint32_t color = 0xFFFFFFFF;    ///< 0xAARRGGBB（非乗算）
    float x = 0.0f;                 ///< オフセット（影など）
    float y = 0.0f;
    float width = 1.0f;             ///< Stroke の線幅
    int join = Miter;               ///< Stroke の角の形
};

/// 文字スタイル
struct BlockStyle {
    float fontSize = 24.0f;
    int fontWeight = 400;
    bool italic = false;
    float letterSpacing = 0.0f;     ///< em 単位
    float wordSpacing = 0.0f;       ///< em 単位
    float fontWidth = 100.0f;       ///< パーセント
    float scaleX = 1.0f;            ///< 字の形には効かない（字間には掛かる）。長体・平体は fontWidth
    float skewX = 0.0f;             ///< 字の形には効かない。斜体は italic
    std::vector<BlockDraw> draw;    ///< 奥から手前の順。空なら白の塗り 1 層
};

//------------------------------------------------------------------------------
// 組版
//------------------------------------------------------------------------------

/// 文字（セル）1 個の置き方
struct GlyphQuad {
    int page = 0;                           ///< アトラスのページ番号
    int srcX = 0, srcY = 0, srcW = 0, srcH = 0; ///< ページ内の矩形（ピクセル）
    float dstX = 0.0f, dstY = 0.0f;         ///< 枠の左上から見たセルの左上（論理座標）
    float dstW = 0.0f, dstH = 0.0f;         ///< 描く大きさ（論理座標）。srcW / renderScale
    int displayIndex = 0;                   ///< 出力順
    int charIndex = 0;                      ///< 論理文字の序数（0 .. charCount()-1）
    int delayMs = -1;                       ///< 表示開始時刻。時間の指定が無ければ -1
};

/// 横書きの 1 行。座標は枠の左上から
struct BlockLine {
    float baselineY = 0.0f;
    float left = 0.0f;
    float advance = 0.0f;                   ///< 送り幅（絵の幅ではない。行末の空白を含む。1 行モードの AlignAdvance では両端の字間を除く）
    int charBegin = 0, charEnd = 0;         ///< 論理文字の序数の範囲。charEnd は含まない
};

class TextBlock {
public:
    enum AlignBasis { AlignInk = 0, AlignAdvance = 1 };
    enum Mode { Line = 0, Box = 1 };
    enum HAlign { AlignLeft = 0, AlignCenter = 1, AlignRight = 2, AlignJustify = 3 };
    enum VAlign { AlignTop = 0, AlignMiddle = 1, AlignBottom = 2 };

    struct Params {
        int mode = Box;                     ///< Line は折り返さず、描いた範囲の幅で揃える
        float width = 0.0f, height = 0.0f;  ///< 枠。Line では width を揃えの基準にだけ使う
        int hAlign = AlignLeft, vAlign = AlignTop;
        float lineSpacing = 0.0f;
        int breakStrategy = 1;              ///< 0: Greedy 1: HighQuality 2: Balanced
        /// 0: 横 1: 縦・列は右から 2: 縦・列は左から。縦は常に枠の中に組み、
        /// height が列の長さ、width が列を並べる幅、hAlign が列の中の揃え
        int writingMode = 0;
        /// 0: 自動 1: 左から右 2: 右から左（hAlign の左右も入れ替わる）。横書きだけに効く
        int direction = 0;
        std::vector<std::string> fontChain; ///< 空なら FontSet::defaultChain()
        std::string locale;                 ///< "ja_JP" 等
        std::map<std::string, BlockStyle> styles; ///< "default" が地の文

        /// 1 なら、Line の横揃えに絵の幅でなく送り幅を使う（行ごとに揃える）。textWidth() /
        /// textHeight() も、どのモードでも、絵の範囲でなく行の送り幅の最大と行の高さになる
        int alignBasis = AlignInk;
        /// 行送り（ベースラインから次のベースラインまで）。0 以下ならフォントの行の高さ + lineSpacing。
        /// 正なら lineSpacing は使わない。1 行目の位置は変わらない。縦書きでは列送り
        float linePitch = 0.0f;
        /// 文字の画像を作る倍率。改行や座標は変わらず、画像だけが細かくなる
        float renderScale = 1.0f;
        /// 文字の倍率（枠に収める縮小用）。タグの中で指定した大きさ、縁取り、影、行送りにも掛かり、
        /// 改行をやり直す。枠の大きさには掛からない
        float textScale = 1.0f;
        /// 寸法だけを求め、画像を作らない。矩形は 1 つも出ない。Line でも送り幅で揃える
        /// 和文と欧文の間の空き（和文の文字の大きさに対する比）。0 以下なら無し。縦書きには効かない
        float autoSpace = 0.0f;
        bool measureOnly = false;
    };

    /// <eval name=...> の値。無ければ false を返す（alt 属性、それも無ければ空になる）。
    /// 値の中のタグは解釈しない
    using Eval = std::function<bool(const std::string& name, std::string& out)>;

    explicit TextBlock(std::shared_ptr<FontSet> fonts);
    ~TextBlock();
    TextBlock(TextBlock&&) noexcept;
    TextBlock& operator=(TextBlock&&) noexcept;
    TextBlock(const TextBlock&) = delete;
    TextBlock& operator=(const TextBlock&) = delete;

    /// タグ付きテキスト（UTF-8）を組む。空文字列でも成功する。フォントが無ければ false
    bool build(const std::string& text, const Params& params, const Eval& eval = Eval());
    void clear();

    bool isValid() const;
    /// 組んだときの FontSet::revision()
    uint32_t fontRevision() const;

    /// 論理文字の数。改行は数えず、絵文字などは見た目の 1 文字、ルビは親文字に含む
    int charCount() const;
    float textWidth() const;
    float textHeight() const;
    /// 行の一覧。縦書きでは空
    const std::vector<BlockLine>& lines() const;
    float totalDelay() const;               ///< 全文字が出るまでの時間 (ms)
    /// 描けないもの（<graph>）を使っているか
    bool hasUnsupportedFeatures() const;

    /// その時刻 (ms) までに表示時刻が来た文字の数
    int calcShowCount(float ms) const;

    /// 矩形の一覧。count は表示文字数（負なら全部）。atlas に載っていない文字は出ない
    void quads(const GlyphAtlas& atlas, int count, std::vector<GlyphQuad>& out) const;

private:
    friend class GlyphAtlas;
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

//------------------------------------------------------------------------------
// アトラス
//------------------------------------------------------------------------------

/**
 * 文字セルを詰めたページの集まり
 *
 * 画素は非乗算の 0xAARRGGBB。ページは pageSize x pageSize で、足りなければ
 * maxPages まで増やす。文字を 1 つずつ捨てる仕組みは無い（clear で全部空にする）。
 */
class GlyphAtlas {
public:
    /// 書き換わった矩形。pitch はバイト数。初めてのページ番号は全面が渡る
    using Upload = std::function<void(int page, int x, int y, int w, int h,
                                      const uint32_t* argb, int pitch)>;

    explicit GlyphAtlas(int pageSize = 1024, int maxPages = 8);
    ~GlyphAtlas();
    GlyphAtlas(GlyphAtlas&&) noexcept;
    GlyphAtlas& operator=(GlyphAtlas&&) noexcept;
    GlyphAtlas(const GlyphAtlas&) = delete;
    GlyphAtlas& operator=(const GlyphAtlas&) = delete;

    /// ページを残したまま空にする。載せ直すまで、これまでの矩形は使えない
    void clear();
    /// 文字セルを載せる。入りきらない文字があれば false（入った分は残る）
    bool add(const TextBlock& block);
    /// 前回から書き換わった範囲を、ページごとに 1 つの矩形で渡す
    void commit(const Upload& upload);

    int pageCount() const;
    int pageSize() const;
    int cellCount() const;
    /// ページの画素（pitch は pageSize() * 4）
    const uint32_t* pagePixels(int page) const;

private:
    friend class TextBlock;
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace richtext

#endif // RICHTEXT_TEXT_BLOCK_HPP
