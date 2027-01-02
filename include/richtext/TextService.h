#ifndef RICHTEXT_TEXT_SERVICE_H
#define RICHTEXT_TEXT_SERVICE_H

/**
 * 文字組みの共有インターフェース
 *
 * 文字を組む側（提供側）と描く側（利用側）が、別々にビルドしたバイナリでもつながるための約束。
 * 中身は描画用コア (TextBlock.hpp) と同じで、境界を越える型だけを固定してある。利用側は
 * このヘッダだけで使え、richtext をリンクしなくてよい。提供側は TextServiceProvider.hpp で作る。
 *
 * このヘッダは C++11 で閉じている。写して使うときは内容を変えないこと。
 *
 * 約束
 *   - 文字列は UTF-8 のポインタと長さ。渡したポインタは、その呼び出しの間だけ有効。
 *     受け取り用のオブジェクト (…Sink) に渡る配列も同じ。
 *   - 戻り値の int32_t は、真偽なら 0 / 1。例外は境界を越えない。
 *   - create… で作ったものは release() で返す。delete しない。
 *   - Params と Style は structSize に sizeof を入れる（initParams / initStyle が入れる）。末尾に
 *     項目が増えても、古い利用側が作った値はそのまま読める。Style の配列は sizeof ではなく
 *     先頭の要素の structSize の幅で進む。
 *   - それ以外の構造体とクラスを変えるときは VERSION を上げる。利用側は、Service::version() が
 *     自分の VERSION と違えば使わない。
 *   - Atlas に渡せるのは、同じ Service が作った Block だけ。
 *   - FontSet は、それを使う Block より先に release() してよい。Service を手放す前に、作ったものを
 *     すべて release() する。
 *   - flags() に FLAG_THREAD_SAFE があれば、別々のオブジェクトを複数のスレッドから同時に使える
 *     （FontSet は 1 つを同時に使ってもよい）。無ければ、提供側が決めた 1 つのスレッドだけで使う。
 *   - 受け取り用のオブジェクトと Eval は、呼び出しの中で同じスレッドから呼ばれる。その中から、
 *     呼び出し中のオブジェクトを触らない。
 */

#include <stddef.h>
#include <stdint.h>

/// 仮想関数の呼び出し規約
#ifndef RT_CALL
#if defined(_MSC_VER) && defined(_M_IX86)
#define RT_CALL __cdecl
#else
#define RT_CALL
#endif
#endif

namespace richtext { namespace service {

const uint32_t VERSION = 2;

enum Flags {
    FLAG_THREAD_SAFE = 1,   ///< どのスレッドからでも使える
    FLAG_FONT_DATA   = 2    ///< FontSet::addFontData に対応している
};

enum Mode         { MODE_LINE = 0, MODE_BOX = 1 };
enum HAlign       { HALIGN_LEFT = 0, HALIGN_CENTER = 1, HALIGN_RIGHT = 2, HALIGN_JUSTIFY = 3 };
enum VAlign       { VALIGN_TOP = 0, VALIGN_MIDDLE = 1, VALIGN_BOTTOM = 2 };
enum DrawType     { DRAW_FILL = 0, DRAW_STROKE = 1 };
enum StrokeJoin   { JOIN_MITER = 0, JOIN_ROUND = 1, JOIN_BEVEL = 2 };
enum AlignBasis   { ALIGN_INK = 0, ALIGN_ADVANCE = 1 };
enum WritingMode  { WRITING_HORIZONTAL = 0, WRITING_VERTICAL_RL = 1, WRITING_VERTICAL_LR = 2 };
enum Direction    { DIRECTION_AUTO = 0, DIRECTION_LTR = 1, DIRECTION_RTL = 2 };
enum BreakStrategy { BREAK_GREEDY = 0, BREAK_HIGH_QUALITY = 1, BREAK_BALANCED = 2 };

//------------------------------------------------------------------------------
// 値
//------------------------------------------------------------------------------

struct Str {
    const char* data;
    uint32_t size;          ///< バイト数。終端の 0 は含まない
};

/// 描画 1 層。奥から手前の順に並べる
struct Draw {
    int32_t type;           ///< DrawType
    uint32_t color;         ///< 0xAARRGGBB（非乗算）
    float x, y;             ///< ずれ（影など）
    float width;            ///< 縁取りの線幅
    int32_t join;           ///< 縁取りの角の形 (StrokeJoin)
};

struct Style {
    uint32_t structSize;
    Str name;               ///< "default" が地の文
    float fontSize;
    int32_t fontWeight;     ///< 1 〜 1000
    int32_t italic;
    float letterSpacing;    ///< em 単位
    float wordSpacing;      ///< em 単位
    float fontWidth;        ///< パーセント
    float scaleX;           ///< 字の形には効かない（字間には掛かる）。長体・平体は fontWidth を使う
    float skewX;            ///< 字の形には効かない。斜体は italic を使う
    const Draw* draws;      ///< 無ければ白の塗り 1 層
    uint32_t drawCount;
};

struct Params {
    uint32_t structSize;
    int32_t mode;           ///< Mode
    int32_t hAlign;         ///< HAlign。縦書きでは列の中の揃え
    int32_t vAlign;         ///< VAlign
    int32_t breakStrategy;  ///< BreakStrategy
    int32_t writingMode;    ///< WritingMode。縦書きは常に枠の中に組む
    int32_t direction;      ///< Direction。横書きだけに効く
    float width, height;    ///< 枠。MODE_LINE では width を揃えの基準にだけ使う
    float lineSpacing;
    Str locale;             ///< "ja_JP" 等
    const Str* fontChain;   ///< 先にあるものを優先。空なら FontSet::setDefaultChain の並び
    uint32_t fontChainCount;
    const Style* styles;
    uint32_t styleCount;

    /// 1 なら、MODE_LINE の横揃えに絵の幅でなく送り幅を使う（行ごとに揃える）。Block::textWidth() /
    /// textHeight() も、どのモードでも、絵の範囲でなく行の送り幅の最大と行の高さになる
    int32_t alignBasis;
    /// 行送り。0 以下ならフォントの行の高さ + lineSpacing。正なら lineSpacing は使わない。
    /// 1 行目の位置は変わらない。縦書きでは列送り
    float linePitch;
    /// 文字の画像を作る倍率。改行や座標は変わらない
    float renderScale;
    /// 文字の倍率。タグの中で指定した大きさ、縁取り、影、行送りにも掛かり、改行をやり直す
    float textScale;
    /// 1 なら寸法だけを求める。矩形は 1 つも出ず、Atlas::add は何もせず 1 を返す
    int32_t measureOnly;
    /// 和文と欧文の間の空き。和文の文字の大きさに対する比（0.25 で四分）。0 以下なら無し。縦書きには効かない。
    /// 漢字・かな・長音と、半角の英数字・記号・ラテン文字が隣り合う所に空ける。全角の記号の隣、間に空白が
    /// ある所、行の頭と末には空けない。送り幅に含み、字間とは別に足す。長体・平体では一緒に伸び縮みする
    float autoSpace;
};

/// 文字 1 つの矩形。描く大きさは srcW / srcH ではなく dstW / dstH
struct Quad {
    int32_t page;
    int32_t srcX, srcY, srcW, srcH;     ///< ページ内の矩形（画素）
    float dstX, dstY, dstW, dstH;       ///< 枠の左上から見た矩形（論理座標）
    int32_t displayIndex;               ///< 出力順
    int32_t charIndex;                  ///< 論理文字の番号（0 .. charCount()-1）
    int32_t delayMs;                    ///< 表示開始時刻。時間の指定が無ければ -1
};

/// 横書きの 1 行（論理座標）
struct Line {
    float baselineY, left;
    float advance;                      ///< 送り幅。行末の空白を含む。MODE_LINE の ALIGN_ADVANCE では両端の字間を除く
    int32_t charBegin, charEnd;         ///< 論理文字の番号の範囲。charEnd は含まない
};

//------------------------------------------------------------------------------
// 利用側が実装するもの
//------------------------------------------------------------------------------

class TextSink {
public:
    virtual void RT_CALL set(Str s) = 0;
protected:
    ~TextSink() {}
};

class QuadSink {
public:
    virtual void RT_CALL quads(const Quad* quads, uint32_t count) = 0;
protected:
    ~QuadSink() {}
};

class LineSink {
public:
    virtual void RT_CALL lines(const Line* lines, uint32_t count) = 0;
protected:
    ~LineSink() {}
};

/// 書き換わった矩形を受け取る。pitch はバイト数。初めてのページ番号では全面が届く
class UploadSink {
public:
    virtual void RT_CALL upload(int32_t page, int32_t x, int32_t y, int32_t w, int32_t h,
                                const uint32_t* argb, int32_t pitch) = 0;
protected:
    ~UploadSink() {}
};

/// <eval name=...> の値を引く。値があれば out.set() して 1、無ければ 0 を返す
class Eval {
public:
    virtual int32_t RT_CALL eval(Str name, TextSink& out) = 0;
protected:
    ~Eval() {}
};

//------------------------------------------------------------------------------
// 提供側が実装するもの
//------------------------------------------------------------------------------

/// フォントの組
class FontSet {
public:
    virtual void RT_CALL release() = 0;
    /// 名前を付けて登録する。key は提供側がフォントを探すための名前（パスなど）。
    /// 太さ 400 の斜体でないものとして扱い、同じ名前の登録をすべて置き換える
    virtual int32_t RT_CALL addFont(Str name, Str key, int32_t faceIndex) = 0;
    /// 太さ (1 〜 1000) と斜体を指定して登録する。同じ名前に重ねて登録でき、Style の fontWeight / italic に
    /// 近いものが選ばれる。同じ太さ・斜体の登録は置き換える。可変フォントなら軸を合わせる。そうでなければ
    /// （軸を扱えない提供側も）、key のフォントをそのまま指定の太さ・斜体のものとして扱う
    virtual int32_t RT_CALL addFontStyle(Str name, Str key, int32_t faceIndex, int32_t weight, int32_t italic) = 0;
    /// メモリ上のフォントを複製して登録する。FLAG_FONT_DATA が無ければ 0
    virtual int32_t RT_CALL addFontData(Str name, const void* data, size_t size, int32_t faceIndex) = 0;
    /// addFontData と同じものを、addFontStyle と同じ扱いで登録する。同じ内容を重ねて登録しても、複製は 1 つで済ませる
    virtual int32_t RT_CALL addFontDataStyle(Str name, const void* data, size_t size, int32_t faceIndex,
                                             int32_t weight, int32_t italic) = 0;
    /// フォント名の並びに名前を付ける
    virtual int32_t RT_CALL addCollection(Str name, const Str* names, uint32_t count) = 0;
    virtual int32_t RT_CALL removeFont(Str name) = 0;
    virtual void RT_CALL clear() = 0;
    virtual void RT_CALL setDefaultChain(const Str* names, uint32_t count) = 0;
    /// 登録内容の世代。Block::fontRevision() と違えば、組み直しとアトラスの作り直しが要る
    virtual uint32_t RT_CALL revision() const = 0;
protected:
    ~FontSet() {}
};

/// 組んだ文章
class Block {
public:
    virtual void RT_CALL release() = 0;
    /// タグ付きテキストを組む。空文字列でも成功する。フォントが無ければ 0。eval は無くてもよい
    virtual int32_t RT_CALL build(Str text, const Params& params, Eval* eval) = 0;
    virtual uint32_t RT_CALL fontRevision() const = 0;
    virtual int32_t RT_CALL charCount() const = 0;
    virtual float RT_CALL textWidth() const = 0;
    virtual float RT_CALL textHeight() const = 0;
    virtual float RT_CALL totalDelay() const = 0;
    /// その時刻 (ms) までに表示時刻が来た文字の数
    virtual int32_t RT_CALL calcShowCount(float ms) const = 0;
    virtual int32_t RT_CALL hasUnsupportedFeatures() const = 0;
    /// 行の一覧を 1 回で渡す。縦書きでは 0 行
    virtual void RT_CALL lines(LineSink& out) const = 0;
protected:
    ~Block() {}
};

/// 文字の画像を詰めたページの集まり。画素は非乗算の 0xAARRGGBB
class Atlas {
public:
    virtual void RT_CALL release() = 0;
    /// ページを残したまま空にする
    virtual void RT_CALL clear() = 0;
    /// 文字の画像を載せる。入りきらない文字があれば 0（入った分は残る）
    virtual int32_t RT_CALL add(const Block& block) = 0;
    /// 前回から書き換わった矩形を渡す
    virtual void RT_CALL commit(UploadSink& out) = 0;
    /// 矩形の一覧を 1 回で渡す。count は表示文字数（負なら全部）
    virtual void RT_CALL quads(const Block& block, int32_t count, QuadSink& out) const = 0;
    virtual int32_t RT_CALL pageCount() const = 0;
    virtual int32_t RT_CALL pageSize() const = 0;
    virtual const uint32_t* RT_CALL pagePixels(int32_t page) const = 0;
protected:
    ~Atlas() {}
};

class Service {
public:
    virtual uint32_t RT_CALL version() const = 0;
    virtual uint32_t RT_CALL flags() const = 0;
    virtual FontSet* RT_CALL createFontSet() = 0;
    virtual Block* RT_CALL createBlock(FontSet& fonts) = 0;
    virtual Atlas* RT_CALL createAtlas(int32_t pageSize, int32_t maxPages) = 0;
protected:
    ~Service() {}
};

//------------------------------------------------------------------------------
// 既定値
//------------------------------------------------------------------------------

inline Str makeStr(const char* data, size_t size) {
    Str s;
    s.data = data;
    s.size = static_cast<uint32_t>(size);
    return s;
}

inline void initDraw(Draw& d) {
    d.type = DRAW_FILL;
    d.color = 0xFFFFFFFFu;
    d.x = 0.0f;
    d.y = 0.0f;
    d.width = 1.0f;
    d.join = JOIN_MITER;
}

inline void initStyle(Style& s) {
    s.structSize = static_cast<uint32_t>(sizeof(Style));
    s.name = makeStr("default", 7);
    s.fontSize = 24.0f;
    s.fontWeight = 400;
    s.italic = 0;
    s.letterSpacing = 0.0f;
    s.wordSpacing = 0.0f;
    s.fontWidth = 100.0f;
    s.scaleX = 1.0f;
    s.skewX = 0.0f;
    s.draws = 0;
    s.drawCount = 0;
}

inline void initParams(Params& p) {
    p.structSize = static_cast<uint32_t>(sizeof(Params));
    p.mode = MODE_BOX;
    p.hAlign = HALIGN_LEFT;
    p.vAlign = VALIGN_TOP;
    p.breakStrategy = BREAK_HIGH_QUALITY;
    p.writingMode = WRITING_HORIZONTAL;
    p.direction = DIRECTION_AUTO;
    p.width = 0.0f;
    p.height = 0.0f;
    p.lineSpacing = 0.0f;
    p.locale = makeStr(0, 0);
    p.fontChain = 0;
    p.fontChainCount = 0;
    p.styles = 0;
    p.styleCount = 0;
    p.alignBasis = ALIGN_INK;
    p.linePitch = 0.0f;
    p.renderScale = 1.0f;
    p.textScale = 1.0f;
    p.measureOnly = 0;
    p.autoSpace = 0.0f;
}

} } // namespace richtext::service

#endif // RICHTEXT_TEXT_SERVICE_H
