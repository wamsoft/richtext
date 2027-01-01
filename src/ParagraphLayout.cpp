/**
 * ParagraphLayout.cpp
 *
 * 複数行テキスト（パラグラフ）のレイアウト処理
 */

#include "richtext/ParagraphLayout.hpp"
#include "richtext/FontManager.hpp"

#include <minikin/Range.h>
#include <minikin/MinikinPaint.h>
#include <minikin/MeasuredText.h>

#ifdef _MSC_VER
#include <BaseTsd.h>
typedef SSIZE_T ssize_t;    // WordBreaker.h が使う
#endif
#include <minikin/LocaleListCache.h>
#include <minikin/WordBreaker.h>

#include <hb.h>

#include <algorithm>
#include <vector>

namespace richtext {

//------------------------------------------------------------------------------
// RectangleLineWidth - 矩形（全行同一幅）
//------------------------------------------------------------------------------

class RectangleLineWidth : public minikin::LineWidth {
public:
    RectangleLineWidth(float width) : width_(width) {}
    float getAt(size_t) const override { return width_; }
    float getMin() const override { return width_; }
private:
    float width_;
};

//------------------------------------------------------------------------------
// 和文と欧文の間の空き
//------------------------------------------------------------------------------

namespace {

enum class CharClass { Other, Mark, Cjk, Latin };

CharClass classify(uint32_t cp) {
    if (cp < 0x80) return (cp > 0x20 && cp < 0x7F) ? CharClass::Latin : CharClass::Other;
    if (0xFF00 <= cp && cp <= 0xFFEF) return CharClass::Other;      // 全角の英数字・半角カナ
    if (cp == 0x30FC) return CharClass::Cjk;                        // 長音
    switch (hb_unicode_script(hb_unicode_funcs_get_default(), cp)) {
    case HB_SCRIPT_HAN: case HB_SCRIPT_HIRAGANA: case HB_SCRIPT_KATAKANA: return CharClass::Cjk;
    case HB_SCRIPT_LATIN: return (0x2000 <= cp && cp < 0x2C00) ? CharClass::Other : CharClass::Latin;
    case HB_SCRIPT_INHERITED: return CharClass::Mark;
    default: return CharClass::Other;
    }
}

} // namespace

void ParagraphLayout::findAutoSpaces() {
    gaps_.clear();
    if (autoSpace_ <= 0.0f) return;

    // 和文の文字の大きさに対する空き。長体・平体では一緒に伸び縮みする
    auto sizeAt = [this](size_t index) {
        for (const auto& run : styleRuns_) {
            if (run.start <= index && index < run.end) return run.style.fontSize * run.style.fontWidth / 100.0f;
        }
        return 0.0f;
    };
    CharClass prev = CharClass::Other;
    size_t prevIndex = 0;
    for (size_t i = 0; i < text_.size();) {
        const size_t index = i;
        uint32_t cp = text_[i++];
        if (0xD800 <= cp && cp < 0xDC00 && i < text_.size() && 0xDC00 <= text_[i] && text_[i] < 0xE000) {
            cp = 0x10000 + ((cp - 0xD800) << 10) + (text_[i++] - 0xDC00);
        }
        const CharClass now = classify(cp);
        if (now == CharClass::Mark) continue;       // 結合文字・異体字は前の文字の一部
        if ((prev == CharClass::Cjk && now == CharClass::Latin) || (prev == CharClass::Latin && now == CharClass::Cjk)) {
            const float gap = autoSpace_ * sizeAt(now == CharClass::Cjk ? index : prevIndex);
            if (gap > 0.0f) {
                if (gaps_.empty()) gaps_.resize(text_.size(), 0.0f);
                gaps_[index] = gap;
            }
        }
        prev = now;
        prevIndex = index;
    }
}

/// 段落を行に分ける。結果の位置は paraText の中の位置
minikin::LineBreakResult ParagraphLayout::breakParagraph(const std::u16string& paraText, size_t paraStart,
                                                         const minikin::MeasuredText& measured,
                                                         float maxWidth) const {
    const RectangleLineWidth lineWidth(maxWidth);
    const minikin::TabStops tabStops(nullptr, 0, 0);
    const bool justified = (breakStrategy_ == BreakStrategy::Balanced);
    auto piece = [](const std::u16string& s) {
        return minikin::U16StringPiece(reinterpret_cast<const uint16_t*>(s.data()), static_cast<uint32_t>(s.size()));
    };
    auto breakLines = [&](const std::u16string& s, const minikin::MeasuredText& m) {
        return minikin::breakIntoLines(piece(s), toMinikinStrategy(), minikin::HyphenationFrequency::None,
                                       justified, m, lineWidth, tabStops);
    };
    const size_t length = paraText.size();
    bool hasGap = false;
    for (size_t i = 1; i < length && !hasGap; ++i) hasGap = getAutoSpace(paraStart + i) > 0.0f;
    if (!hasGap) return breakLines(paraText, measured);

    // 空きを含めて行に分ける。行末に来た空きは幅に数えないので、折り返してよい所の空きは、行末で
    // 幅に数えられない空白の文字として挟む。折り返せない所の空きは、前の文字の幅に足す
    std::vector<bool> breakable(length + 1, false);
    {
        minikin::WordBreaker breaker;
        breaker.setText(reinterpret_cast<const uint16_t*>(paraText.data()), length);
        uint32_t locale = 0;
        bool first = true;
        ssize_t next = 0;
        for (const auto& run : measured.runs) {
            const auto range = run->getRange();
            if (first || locale != run->getLocaleListId()) {
                locale = run->getLocaleListId();
                first = false;
                const minikin::LocaleList& locales = minikin::LocaleListCache::getById(locale);
                next = breaker.followingWithLocale(locales.empty() ? minikin::Locale() : locales[0], range.getStart());
            }
            while (0 <= next && next <= static_cast<ssize_t>(range.getEnd()) && next <= static_cast<ssize_t>(length)) {
                breakable[next] = true;
                if (next == static_cast<ssize_t>(length)) break;
                next = breaker.next();
            }
        }
        breaker.finish();
    }

    std::u16string spaced;
    std::vector<float> widths;
    std::vector<size_t> original;               // spaced の位置 → paraText の位置
    std::vector<size_t> position(length + 1);   // paraText の位置 → spaced の位置
    for (size_t i = 0; i < length; ++i) {
        const float gap = i > 0 ? getAutoSpace(paraStart + i) : 0.0f;
        if (gap > 0.0f && breakable[i]) {
            spaced += u'\u200A';
            widths.push_back(gap);
            original.push_back(i);
        } else if (gap > 0.0f) {
            size_t k = widths.size();
            while (k > 1 && widths[k - 1] == 0.0f) --k;     // 幅 0 の結合文字などを飛ばす
            widths[k - 1] += gap;
        }
        position[i] = spaced.size();
        spaced += paraText[i];
        widths.push_back(measured.widths[i]);
        original.push_back(i);
    }
    position[length] = spaced.size();
    original.push_back(length);

    minikin::MeasuredTextBuilder builder;
    for (const auto& run : measured.runs) {
        const auto range = run->getRange();
        builder.addStyleRun(static_cast<int32_t>(position[range.getStart()]), static_cast<int32_t>(position[range.getEnd()]),
                            minikin::MinikinPaint(*run->getPaint()), run->isRtl());
    }
    auto spacedMeasured = builder.build(piece(spaced), false, false, nullptr);
    spacedMeasured->widths = std::move(widths);

    const auto lines = breakLines(spaced, *spacedMeasured);
    minikin::LineBreakResult result;
    size_t start = 0;
    for (size_t i = 0; i < lines.breakPoints.size(); ++i) {
        const size_t end = original[lines.breakPoints[i]];
        if (end <= start) continue;             // 挟んだ空白だけの行
        const auto extent = measured.getExtent(piece(paraText), minikin::Range(static_cast<uint32_t>(start),
                                                                              static_cast<uint32_t>(end)));
        result.breakPoints.push_back(static_cast<int>(end));
        result.widths.push_back(lines.widths[i]);
        result.ascents.push_back(extent.ascent);
        result.descents.push_back(extent.descent);
        result.flags.push_back(lines.flags[i]);
        start = end;
    }
    return result;
}

//------------------------------------------------------------------------------
// ParagraphLayout
//------------------------------------------------------------------------------

ParagraphLayout::ParagraphLayout() = default;

minikin::BreakStrategy ParagraphLayout::toMinikinStrategy() const {
    switch (breakStrategy_) {
    case BreakStrategy::Greedy:
        return minikin::BreakStrategy::Greedy;
    case BreakStrategy::HighQuality:
        return minikin::BreakStrategy::HighQuality;
    case BreakStrategy::Balanced:
        return minikin::BreakStrategy::Balanced;
    default:
        return minikin::BreakStrategy::HighQuality;
    }
}

void ParagraphLayout::layout(const std::u16string& text,
                             float maxWidth,
                             const TextStyle& style) {
    // 単一スタイルを StyleRun に変換
    std::vector<StyleRun> runs;
    StyleRun run;
    run.start = 0;
    run.end = text.size();
    run.style = style;
    runs.push_back(run);

    layout(text, maxWidth, runs);
}

void ParagraphLayout::layout(const std::u16string& text,
                             float maxWidth,
                             const std::vector<StyleRun>& styleRuns) {
    text_ = text;
    styleRuns_ = styleRuns;
    maxWidth_ = maxWidth;
    lines_.clear();
    totalHeight_ = 0;
    charCountCached_ = false;
    gaps_.clear();

    if (text.empty() || styleRuns.empty()) {
        return;
    }

    findAutoSpaces();

    // テキスト全体の MeasuredText を構築（getRunWidth 用）
    const uint16_t* textData = reinterpret_cast<const uint16_t*>(text_.data());
    uint32_t textLen = static_cast<uint32_t>(text_.size());

    minikin::MeasuredTextBuilder fullBuilder;
    for (const auto& run : styleRuns_) {
        if (!run.style.fontCollection) continue;
        minikin::MinikinPaint paint(run.style.fontCollection);
        run.style.applyTo(paint);
        fullBuilder.addStyleRun(
            static_cast<uint32_t>(run.start),
            static_cast<uint32_t>(run.end),
            std::move(paint),
            minikin::isRtl(run.style.bidi)
        );
    }

    const bool computeHyphenation = false;
    const bool computeLayout = false;
    minikin::MeasuredText* hint = nullptr;

    measuredText_ = fullBuilder.build(
        minikin::U16StringPiece(textData, textLen),
        computeHyphenation, computeLayout, hint
    );

    if (!measuredText_) {
        return;
    }

    // テキストを改行文字(\n)で分割し、各段落を個別にレイアウトする
    // minikin の breakIntoLines は \n を強制改行として扱わないため
    std::vector<std::pair<size_t, size_t>> paragraphs;
    {
        size_t start = 0;
        for (size_t i = 0; i <= text_.size(); ++i) {
            if (i == text_.size() || text_[i] == u'\n') {
                paragraphs.push_back({start, i});
                start = i + 1;
            }
        }
    }

    for (const auto& para : paragraphs) {
        size_t paraStart = para.first;
        size_t paraEnd = para.second;

        if (paraStart > text_.size()) break;

        // 空段落（連続改行や末尾改行）は空行として追加
        if (paraStart >= paraEnd) {
            LineInfo emptyLine;
            emptyLine.startIndex = paraStart;
            emptyLine.endIndex = paraStart;
            emptyLine.width = 0;
            if (!styleRuns_.empty()) {
                emptyLine.ascent = -(styleRuns_[0].style.fontSize * 0.8f);
                emptyLine.descent = styleRuns_[0].style.fontSize * 0.2f;
            } else {
                emptyLine.ascent = -16.0f;
                emptyLine.descent = 4.0f;
            }
            if (!lines_.empty()) {
                totalHeight_ += lineSpacing_;
            }
            lines_.push_back(emptyLine);
            totalHeight_ += emptyLine.height();
            continue;
        }

        // 段落用の MeasuredText を構築
        std::u16string paraText = text_.substr(paraStart, paraEnd - paraStart);
        const uint16_t* paraData = reinterpret_cast<const uint16_t*>(paraText.data());
        uint32_t paraLen = static_cast<uint32_t>(paraText.size());

        minikin::MeasuredTextBuilder paraBuilder;
        for (const auto& run : styleRuns_) {
            if (!run.style.fontCollection) continue;
            size_t overlapStart = std::max(run.start, paraStart);
            size_t overlapEnd = std::min(run.end, paraEnd);
            if (overlapStart >= overlapEnd) continue;

            minikin::MinikinPaint paint(run.style.fontCollection);
            run.style.applyTo(paint);
            paraBuilder.addStyleRun(
                static_cast<uint32_t>(overlapStart - paraStart),
                static_cast<uint32_t>(overlapEnd - paraStart),
                std::move(paint),
                minikin::isRtl(run.style.bidi)
            );
        }

        auto paraMeasured = paraBuilder.build(
            minikin::U16StringPiece(paraData, paraLen),
            computeHyphenation, computeLayout, hint
        );
        if (!paraMeasured) continue;

        const auto breakResult = breakParagraph(paraText, paraStart, *paraMeasured, maxWidth);

        // 行情報を構築（インデックスを元テキストのオフセットに変換）
        size_t lastBreak = 0;
        for (size_t i = 0; i < breakResult.breakPoints.size(); ++i) {
            LineInfo line;
            line.startIndex = paraStart + lastBreak;
            line.endIndex = paraStart + breakResult.breakPoints[i];
            line.width = breakResult.widths[i];
            line.ascent = breakResult.ascents[i];
            line.descent = breakResult.descents[i];

            if (!lines_.empty()) {
                totalHeight_ += lineSpacing_;
            }
            lines_.push_back(line);
            totalHeight_ += line.height();

            lastBreak = breakResult.breakPoints[i];
        }
    }
}

TextLayout ParagraphLayout::getLineLayout(size_t lineIndex, const TextStyle& style) const {
    TextLayout layout;

    if (lineIndex >= lines_.size()) {
        return layout;
    }

    const LineInfo& line = lines_[lineIndex];
    std::u16string lineText = text_.substr(line.startIndex, line.endIndex - line.startIndex);

    layout.layout(std::move(lineText), style);

    return layout;
}

size_t ParagraphLayout::getTotalCharCount() const {
    if (charCountCached_) return cachedTotalCharCount_;

    size_t total = 0;
    TextStyle defaultStyle;
    if (!styleRuns_.empty()) defaultStyle = styleRuns_[0].style;

    for (size_t i = 0; i < lines_.size(); ++i) {
        TextLayout lineLayout = getLineLayout(i, defaultStyle);
        total += lineLayout.getCharCount();
    }

    cachedTotalCharCount_ = total;
    charCountCached_ = true;
    return total;
}

float ParagraphLayout::getRunWidth(size_t start, size_t end) const {
    if (!measuredText_ || start >= end) {
        return 0.0f;
    }
    if (end > measuredText_->widths.size()) {
        end = measuredText_->widths.size();
    }
    float width = 0.0f;
    for (size_t i = start; i < end; ++i) {
        width += measuredText_->widths[i];
    }
    return width;
}

float ParagraphLayout::getTotalHeight() const {
    if (linePitch_ <= 0.0f || lines_.empty()) return totalHeight_;
    float bottom = 0.0f;
    for (size_t i = 0; i < lines_.size(); ++i) {
        bottom = std::max(bottom, -lines_[0].ascent + linePitch_ * static_cast<float>(i) + lines_[i].descent);
    }
    return bottom;
}

ParagraphLayout::RenderPosition ParagraphLayout::getLinePosition(
    size_t lineIndex,
    float rectX, float rectY,
    float rectWidth, float rectHeight,
    HAlign hAlign,
    VAlign vAlign) const {

    RenderPosition pos = { rectX, rectY };

    if (lineIndex >= lines_.size()) {
        return pos;
    }

    const LineInfo& line = lines_[lineIndex];

    // 水平アライン
    switch (hAlign) {
    case HAlign::Left:
        pos.x = rectX;
        break;
    case HAlign::Center:
        pos.x = rectX + (rectWidth - line.width) / 2.0f;
        break;
    case HAlign::Right:
        pos.x = rectX + rectWidth - line.width;
        break;
    case HAlign::Justify:
        pos.x = rectX;  // 両端揃えは行幅を調整（別途処理）
        break;
    }

    // 垂直位置の計算（lineIndex までの累積高さ）
    float yOffset = 0;
    if (linePitch_ > 0.0f) {
        yOffset = -lines_[0].ascent + linePitch_ * static_cast<float>(lineIndex);
    } else for (size_t i = 0; i <= lineIndex; ++i) {
        if (i > 0) {
            yOffset += lineSpacing_;
        }
        yOffset += -lines_[i].ascent;  // ascent は負の値
        if (i < lineIndex) {
            yOffset += lines_[i].descent;
        }
    }

    // 垂直アライン
    switch (vAlign) {
    case VAlign::Top:
        pos.y = rectY + yOffset;
        break;
    case VAlign::Middle:
        pos.y = rectY + (rectHeight - getTotalHeight()) / 2.0f + yOffset;
        break;
    case VAlign::Bottom:
        pos.y = rectY + rectHeight - getTotalHeight() + yOffset;
        break;
    }

    return pos;
}

} // namespace richtext
