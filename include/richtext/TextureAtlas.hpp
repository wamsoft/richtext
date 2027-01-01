#ifndef RICHTEXT_TEXTURE_ATLAS_HPP
#define RICHTEXT_TEXTURE_ATLAS_HPP

#include <vector>
#include <unordered_map>
#include <cstdint>
#include <memory>
#include <algorithm>
#include <iterator>

#include "richtext/TextLayout.hpp"
#include "richtext/ParagraphLayout.hpp"
#include "richtext/StyledLayout.hpp"
#include "richtext/Appearance.hpp"
#include "richtext/TextStyle.hpp"

namespace richtext {
struct RectF;
} // namespace richtext

namespace richtext {

/**
 * 仮想テクスチャインタフェース
 *
 * GPU テクスチャの抽象化。ホスト側が実装して渡す。
 */
class ITexture {
public:
    virtual ~ITexture() = default;

    /** テクスチャ幅 */
    virtual int getWidth() const = 0;
    /** テクスチャ高さ */
    virtual int getHeight() const = 0;

    /**
     * テクスチャの矩形領域に ARGB ピクセルを書き込む
     * @param x 書き込み先X
     * @param y 書き込み先Y
     * @param width 幅
     * @param height 高さ
     * @param pixels ARGB ピクセルデータ
     * @param pitch 1行のバイト数
     */
    virtual void update(int x, int y, int width, int height,
                        const uint32_t* pixels, int pitch) = 0;
};

/**
 * コピー矩形情報（テクスチャアトラスからの転送単位）
 */
struct CopyRect {
    // ソース（テクスチャアトラス内）
    int srcX, srcY, srcWidth, srcHeight;
    // デスティネーション（画面上）
    float dstX, dstY;
    // 表示順序インデックス（逐次表示用）
    int displayIndex;
    // 元テキストでの文字位置
    int charIndex = -1;
    // 表示タイミング（ms、-1 = 未設定）
    float delay = -1.0f;
    // リンク番号（-1 = なし）
    int linkIndex = -1;
    // 種類（0 = 本文、1 = ルビ、2 = 縦組みの注記）
    int kind = 0;
};

/**
 * 文字セル 1 個の画像（TextureAtlas::rasterizeGlyphCell の結果）
 *
 * グリフを外観（縁取り・影）込み・変形（回転・倍率）込みで描き、インクのある範囲で切り抜いたもの。
 * 描画先では「グリフの位置 (glyph.x, glyph.y を足したペン位置) + offsetX/offsetY」に左上を置く。
 */
struct GlyphCell {
    int width = 0, height = 0;
    float offsetX = 0, offsetY = 0;
    std::vector<uint32_t> pixels;   ///< 非乗算 ARGB、width * height
};

/**
 * テクスチャアトラス
 *
 * グリフを事前レンダリングしてテクスチャに格納し、
 * コピー矩形配列で表示順に転送する。
 */
class TextureAtlas {
public:
    /**
     * コンストラクタ
     * @param texture テクスチャ（所有権は呼び出し側が保持）
     */
    explicit TextureAtlas(ITexture* texture);

    ~TextureAtlas();

    /**
     * アトラスをクリア
     */
    void clear();

    /**
     * TextLayout のグリフをアトラスに追加
     * 同一グリフ（font + glyphId + style + appearance）は重複排除される。
     * @param layout TextLayout
     * @param appearance 描画外観
     * @return 成功時 true
     */
    bool addLayout(const TextLayout& layout,
                   const Appearance& appearance);

    /**
     * ParagraphLayout のグリフをアトラスに追加
     * @param para ParagraphLayout
     * @param style テキストスタイル
     * @param appearance 描画外観
     * @return 成功時 true
     */
    bool addParagraphLayout(const ParagraphLayout& para,
                            const TextStyle& style,
                            const Appearance& appearance);

    /**
     * StyledLayout のグリフをアトラスに追加
     * @param layout StyledLayout
     * @return 成功時 true
     */
    bool addStyledLayout(const StyledLayout& layout);

    /**
     * アトラスをテクスチャに書き込み（確定）
     * addLayout/addParagraphLayout で追加したグリフを
     * テクスチャにレンダリングする。
     */
    void commit();

    /**
     * 表示用コピー矩形配列を生成
     * @param layout TextLayout
     * @param x 描画開始X
     * @param y 描画開始Y（ベースライン）
     * @param appearance 描画外観（キャッシュキーに使用）
     * @param maxChars 最大文字数（-1 = 全て）
     * @return コピー矩形配列（表示順）
     */
    std::vector<CopyRect> getCopyRects(const TextLayout& layout,
                                       float x, float y,
                                       const Appearance& appearance,
                                       int maxChars = -1) const;

    /**
     * 表示用コピー矩形配列を生成（パラグラフ）
     * @param para ParagraphLayout
     * @param rect 描画領域
     * @param hAlign 水平アライン
     * @param vAlign 垂直アライン
     * @param style テキストスタイル
     * @param appearance 描画外観（キャッシュキーに使用）
     * @param maxChars 最大文字数（-1 = 全て）
     * @return コピー矩形配列（表示順）
     */
    std::vector<CopyRect> getCopyRects(const ParagraphLayout& para,
                                       const RectF& rect,
                                       ParagraphLayout::HAlign hAlign,
                                       ParagraphLayout::VAlign vAlign,
                                       const TextStyle& style,
                                       const Appearance& appearance,
                                       int maxChars = -1) const;

    /**
     * 表示用コピー矩形配列を生成（StyledLayout）
     * @param layout StyledLayout
     * @param x 描画開始X
     * @param y 描画開始Y
     * @param maxChars 最大文字数（-1 = 全て）
     * @param resolvedTimings 解決済みタイミング配列（nullptr 可、指定時は delay を設定）
     * @return コピー矩形配列（表示順）
     */
    std::vector<CopyRect> getCopyRects(const StyledLayout& layout,
                                       float x, float y,
                                       int maxChars = -1,
                                       const std::vector<ResolvedTiming>* resolvedTimings = nullptr) const;

    // ------------------------------------------------------------------
    // 文字セル（別の描画系が同じセルを作れるように公開する）
    // ------------------------------------------------------------------

    // 文字セルの重複排除キー
    // キー: font + glyphId + 文字サイズ + fontWidth + fakery + 回転 + 倍率 + appearance
    struct GlyphKey {
        // FontFace::GetUniqueId()。番地だと、解放後に別のフォントが同じ番地に来たとき取り違える
        int32_t fontId;
        uint32_t glyphId;
        uint32_t fontSizeQ;       // glyphFontSize() * 64 で量子化（ルビ・注記の文字サイズを含む）
        uint32_t fontWidthQ;      // fontWidth * 64 で量子化
        uint8_t fakeryFlags;      // bit0: fakeBold, bit1: fakeItalic
        int32_t rotationQ;        // rotation * 4096 で量子化
        int32_t scaleXQ;          // scaleX * 4096 で量子化
        int32_t scaleYQ;          // scaleY * 4096 で量子化
        size_t appearanceHash;    // Appearance のハッシュ値
        uint32_t decorationColor = 0;     // 下線・取り消し線の色（線が無ければ 0）
        int32_t decorationQ[8] = {};      // 下線・取り消し線の矩形 * 64 で量子化
        bool operator==(const GlyphKey& o) const {
            return fontId == o.fontId && glyphId == o.glyphId
                && fontSizeQ == o.fontSizeQ && fontWidthQ == o.fontWidthQ
                && fakeryFlags == o.fakeryFlags
                && rotationQ == o.rotationQ && scaleXQ == o.scaleXQ && scaleYQ == o.scaleYQ
                && appearanceHash == o.appearanceHash
                && decorationColor == o.decorationColor
                && std::equal(std::begin(decorationQ), std::end(decorationQ), std::begin(o.decorationQ));
        }
    };
    struct GlyphKeyHash {
        size_t operator()(const GlyphKey& k) const {
            size_t h = static_cast<size_t>(k.fontId) * 2654435761u;
            h ^= static_cast<size_t>(k.glyphId) * 2654435761u;
            h ^= static_cast<size_t>(k.fontSizeQ) * 40503u;
            h ^= static_cast<size_t>(k.fontWidthQ) * 16777619u;
            h ^= static_cast<size_t>(k.fakeryFlags) * 2246822519u;
            h ^= static_cast<size_t>(static_cast<uint32_t>(k.rotationQ)) * 3266489917u;
            h ^= static_cast<size_t>(static_cast<uint32_t>(k.scaleXQ)) * 668265263u;
            h ^= static_cast<size_t>(static_cast<uint32_t>(k.scaleYQ)) * 374761393u;
            h ^= k.appearanceHash * 13;
            h ^= static_cast<size_t>(k.decorationColor) * 2654435769u;
            for (int32_t q : k.decorationQ) h = h * 31 + static_cast<uint32_t>(q);
            return h;
        }
    };

    /// 文字セルのキー
    static GlyphKey makeKey(const GlyphInfo& glyph, const TextStyle& style,
                            const Appearance& appearance);
    /// 文字セルのキー（下線・取り消し線を含む）
    static GlyphKey makeKey(const StyledLayout::GlyphPlacement& placement, const TextStyle& style,
                            const Appearance& appearance);

    /**
     * 文字セルを 1 個描く
     * 大きめの領域にペン位置を中心にして描き、インクのある範囲 (+1px) で切り抜く。
     * インクの無いグリフ（空白など）は 1x1 の透明セルになる。
     */
    static bool rasterizeGlyphCell(const GlyphInfo& glyph, const TextStyle& style,
                                   const Appearance& appearance, GlyphCell& out);
    /// 文字セルを 1 個描く（下線・取り消し線の受け持ち分も描き込む）
    static bool rasterizeGlyphCell(const StyledLayout::GlyphPlacement& placement, const TextStyle& style,
                                   const Appearance& appearance, GlyphCell& out);

private:
    ITexture* texture_;

    struct AtlasEntry {
        int atlasX, atlasY;
        int atlasWidth, atlasHeight;
        // グリフ原点からのオフセット（Appearance の装飾分を含む）
        float offsetX, offsetY;
    };

    std::unordered_map<GlyphKey, AtlasEntry, GlyphKeyHash> glyphMap_;

    // Shelf packing
    int currentX_ = 0;
    int currentY_ = 0;
    int shelfHeight_ = 0;
    int padding_ = 1;

    // 内部レンダリングバッファ
    std::vector<uint32_t> renderBuffer_;
    int bufferWidth_ = 0;
    int bufferHeight_ = 0;

    bool allocateRect(int width, int height, int& outX, int& outY);
    bool renderGlyphToAtlas(const GlyphInfo& glyph,
                            const TextStyle& style,
                            const Appearance& appearance);
    bool storeCell(const GlyphKey& key, const GlyphCell& cell);
};

} // namespace richtext

#endif // RICHTEXT_TEXTURE_ATLAS_HPP
