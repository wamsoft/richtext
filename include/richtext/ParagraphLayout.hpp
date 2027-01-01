#ifndef RICHTEXT_PARAGRAPH_LAYOUT_HPP
#define RICHTEXT_PARAGRAPH_LAYOUT_HPP

#include <string>
#include <vector>
#include <memory>

#include <minikin/MeasuredText.h>
#include <minikin/LineBreaker.h>
#include <minikin/FontCollection.h>

#include "richtext/TextStyle.hpp"
#include "richtext/TextLayout.hpp"

namespace richtext {

/**
 * パラグラフレイアウト
 * 
 * 複数行テキスト（パラグラフ）のレイアウト結果を保持する。
 */
class ParagraphLayout {
public:
    /**
     * 水平アライン
     */
    enum class HAlign {
        Left,       // 左揃え
        Center,     // 中央揃え
        Right,      // 右揃え
        Justify     // 両端揃え
    };
    
    /**
     * 垂直アライン
     */
    enum class VAlign {
        Top,        // 上揃え
        Middle,     // 中央揃え
        Bottom      // 下揃え
    };
    
    /**
     * 行分割戦略
     */
    enum class BreakStrategy {
        Greedy,         // 高速（各改行候補で即座に判断）
        HighQuality,    // 高品質（Knuth-Plassアルゴリズム）
        Balanced        // バランス（各行の長さを均等に）
    };
    
    /**
     * スタイル区間
     */
    struct StyleRun {
        size_t start;       // 開始文字位置（UTF-16単位）
        size_t end;         // 終了文字位置（UTF-16単位）
        TextStyle style;    // この区間のスタイル
    };
    
    /**
     * 行情報
     */
    struct LineInfo {
        size_t startIndex;  // 開始文字位置
        size_t endIndex;    // 終了文字位置
        float width;        // 行幅
        float ascent;       // アセント（負の値）
        float descent;      // ディセント（正の値）
        float height() const { return -ascent + descent; }
    };
    
    /**
     * 描画位置
     */
    struct RenderPosition {
        float x;
        float y;
    };
    
    // ------------------------------------------------------------------
    // コンストラクタ・設定
    // ------------------------------------------------------------------
    
    /**
     * デフォルトコンストラクタ
     */
    ParagraphLayout();
    
    /**
     * 行分割戦略の設定
     */
    void setBreakStrategy(BreakStrategy strategy) { breakStrategy_ = strategy; }
    
    /**
     * 行分割戦略の取得
     */
    BreakStrategy getBreakStrategy() const { return breakStrategy_; }
    
    /**
     * 行間（デフォルト: 0）
     */
    void setLineSpacing(float spacing) { lineSpacing_ = spacing; }
    float getLineSpacing() const { return lineSpacing_; }

    /**
     * 行送り（ベースラインから次のベースラインまで。0 以下ならフォントの行の高さ + 行間）
     *
     * 1 行目の位置は変わらない。全体の高さは、1 行目の上端から全行の下端の最大まで。
     * getTotalHeight() と getLinePosition() に効く。
     */
    void setLinePitch(float pitch) { linePitch_ = pitch > 0.0f ? pitch : 0.0f; }
    float getLinePitch() const { return linePitch_; }

    /**
     * 和文と欧文の間の空き（和文の文字の大きさに対する比。0 以下なら無し）
     *
     * 漢字・かなと、半角の英数字・記号・ラテン文字が隣り合う所に空ける。全角の記号の隣、間に空白が
     * ある所、行の頭と末には空けない。改行の計算と LineInfo::width に含む。getRunWidth() には含まない
     * ので、文字を並べる側が getAutoSpace() の分をずらす（StyledLayout が行う）。
     */
    void setAutoSpace(float em) { autoSpace_ = em > 0.0f ? em : 0.0f; }
    /// index の文字の前に空ける幅。その文字が行頭のときは使わない
    float getAutoSpace(size_t index) const { return index < gaps_.size() ? gaps_[index] : 0.0f; }
    
    // ------------------------------------------------------------------
    // レイアウト
    // ------------------------------------------------------------------
    
    /**
     * パラグラフレイアウト実行（単一スタイル）
     * @param text UTF-16テキスト
     * @param maxWidth 最大幅
     * @param style テキストスタイル
     */
    void layout(const std::u16string& text,
                float maxWidth,
                const TextStyle& style);
    
    /**
     * パラグラフレイアウト実行（複数スタイル）
     * @param text UTF-16テキスト
     * @param maxWidth 最大幅
     * @param styleRuns スタイル区間配列
     */
    void layout(const std::u16string& text,
                float maxWidth,
                const std::vector<StyleRun>& styleRuns);
    
    // ------------------------------------------------------------------
    // 結果取得
    // ------------------------------------------------------------------
    
    /**
     * 行数
     */
    size_t getLineCount() const { return lines_.size(); }
    
    /**
     * 全行の高さ合計
     */
    float getTotalHeight() const;
    
    /**
     * 最大行幅
     */
    float getMaxWidth() const { return maxWidth_; }
    
    /**
     * 行情報の取得
     * @param index 行インデックス
     */
    const LineInfo& getLine(size_t index) const { return lines_[index]; }
    
    /**
     * 全行情報
     */
    const std::vector<LineInfo>& getLines() const { return lines_; }
    
    /**
     * 行のレイアウトを取得
     * @param lineIndex 行インデックス
     * @param style この行のスタイル（複数スタイルの場合は最初のスタイル）
     * @return TextLayout
     */
    TextLayout getLineLayout(size_t lineIndex, const TextStyle& style) const;

    /**
     * 指定範囲の文字アドバンス幅合計を取得
     *
     * MeasuredText の文字幅を使用するため、行分割時の計算結果と整合する。
     * @param start 開始文字位置（UTF-16単位）
     * @param end 終了文字位置（UTF-16単位）
     * @return 幅の合計
     */
    float getRunWidth(size_t start, size_t end) const;
    
    /**
     * 行の描画位置を計算
     * @param lineIndex 行インデックス
     * @param rectX 描画領域の左端
     * @param rectY 描画領域の上端
     * @param rectWidth 描画領域の幅
     * @param rectHeight 描画領域の高さ
     * @param hAlign 水平アライン
     * @param vAlign 垂直アライン
     * @return 描画位置
     */
    RenderPosition getLinePosition(size_t lineIndex,
                                   float rectX, float rectY,
                                   float rectWidth, float rectHeight,
                                   HAlign hAlign,
                                   VAlign vAlign) const;
    
    /**
     * 元テキストの取得
     */
    const std::u16string& getText() const { return text_; }

    /**
     * 全行の文字数合計を取得
     * 各行の TextLayout を生成してユニーク charIndex 数を合算する。
     * @return 総文字数
     */
    size_t getTotalCharCount() const;

private:
    std::u16string text_;
    std::vector<LineInfo> lines_;
    std::vector<StyleRun> styleRuns_;
    
    float totalHeight_ = 0;
    float maxWidth_ = 0;
    float lineSpacing_ = 0;
    float linePitch_ = 0;
    float autoSpace_ = 0;
    std::vector<float> gaps_;       ///< 文字の前の空き。1 つも無ければ空
    BreakStrategy breakStrategy_ = BreakStrategy::HighQuality;
    mutable size_t cachedTotalCharCount_ = 0;
    mutable bool charCountCached_ = false;
    
    // minikin の結果キャッシュ
    std::unique_ptr<minikin::MeasuredText> measuredText_;
    minikin::LineBreakResult breakResult_;
    
    minikin::BreakStrategy toMinikinStrategy() const;
    void findAutoSpaces();
    minikin::LineBreakResult breakParagraph(const std::u16string& paraText, size_t paraStart,
                                            const minikin::MeasuredText& measured, float maxWidth) const;
};

} // namespace richtext

#endif // RICHTEXT_PARAGRAPH_LAYOUT_HPP
