/**
 * TextService.cpp
 *
 * 共有インターフェース (TextService.h) の実装。描画用コアへ型を詰め替えるだけ
 */

#include "richtext/TextServiceProvider.hpp"

#include <algorithm>
#include <cstring>

namespace richtext {

namespace {

namespace sv = service;

static_assert(int(sv::MODE_BOX) == int(TextBlock::Box) && int(sv::HALIGN_JUSTIFY) == int(TextBlock::AlignJustify)
              && int(sv::VALIGN_BOTTOM) == int(TextBlock::AlignBottom)
              && int(sv::ALIGN_ADVANCE) == int(TextBlock::AlignAdvance)
              && int(sv::DRAW_STROKE) == int(BlockDraw::Stroke) && int(sv::JOIN_BEVEL) == int(BlockDraw::Bevel), "enum values must match");

std::string toString(sv::Str s) { return s.data ? std::string(s.data, s.size) : std::string(); }
sv::Str toStr(const std::string& s) { return sv::makeStr(s.data(), s.size()); }

std::vector<std::string> toStrings(const sv::Str* list, uint32_t count) {
    std::vector<std::string> out;
    for (uint32_t i = 0; list && i < count; ++i) out.push_back(toString(list[i]));
    return out;
}

/// 利用側の構造体の、知っている範囲だけを読む。足りない項目は既定値のまま
template <typename T>
void readStruct(T& out, const void* in, uint32_t structSize) {
    std::memcpy(&out, in, std::min<size_t>(structSize, sizeof(T)));
}

/// 境界を越えて例外を出さない
template <typename R, typename F>
R guarded(R failed, F&& f) {
    try {
        return f();
    } catch (...) {
        return failed;
    }
}

class FontSetImpl final : public sv::FontSet {
public:
    explicit FontSetImpl(std::shared_ptr<richtext::FontSet> s) : set(std::move(s)) {}

    void RT_CALL release() override { delete this; }
    int32_t RT_CALL addFont(sv::Str name, sv::Str key, int32_t faceIndex) override {
        return guarded(0, [&] { return int32_t(set->addFont(toString(name), toString(key), faceIndex)); });
    }
    int32_t RT_CALL addFontStyle(sv::Str name, sv::Str key, int32_t faceIndex, int32_t weight, int32_t italic) override {
        return guarded(0, [&] {
            return int32_t(set->addFontStyle(toString(name), toString(key), faceIndex, weight, italic != 0));
        });
    }
    int32_t RT_CALL addFontData(sv::Str name, const void* data, size_t size, int32_t faceIndex) override {
        return guarded(0, [&] { return int32_t(set->addFont(toString(name), data, size, faceIndex)); });
    }
    int32_t RT_CALL addFontDataStyle(sv::Str name, const void* data, size_t size, int32_t faceIndex,
                                     int32_t weight, int32_t italic) override {
        return guarded(0, [&] {
            return int32_t(set->addFontStyle(toString(name), data, size, faceIndex, weight, italic != 0));
        });
    }
    int32_t RT_CALL addCollection(sv::Str name, const sv::Str* names, uint32_t count) override {
        return guarded(0, [&] { return int32_t(set->addCollection(toString(name), toStrings(names, count))); });
    }
    int32_t RT_CALL removeFont(sv::Str name) override {
        return guarded(0, [&] { return int32_t(set->removeFont(toString(name))); });
    }
    void RT_CALL clear() override {
        guarded(0, [&] { set->clear(); return 0; });
    }
    void RT_CALL setDefaultChain(const sv::Str* names, uint32_t count) override {
        guarded(0, [&] { set->setDefaultChain(toStrings(names, count)); return 0; });
    }
    uint32_t RT_CALL revision() const override { return set->revision(); }

    const std::shared_ptr<richtext::FontSet> set;
};

class BlockImpl final : public sv::Block {
public:
    explicit BlockImpl(std::shared_ptr<richtext::FontSet> fonts) : block(std::move(fonts)) {}

    void RT_CALL release() override { delete this; }

    int32_t RT_CALL build(sv::Str text, const sv::Params& in, sv::Eval* eval) override {
        return guarded(0, [&] { return int32_t(doBuild(text, in, eval)); });
    }
    uint32_t RT_CALL fontRevision() const override { return block.fontRevision(); }
    int32_t RT_CALL charCount() const override { return block.charCount(); }
    float RT_CALL textWidth() const override { return block.textWidth(); }
    float RT_CALL textHeight() const override { return block.textHeight(); }
    float RT_CALL totalDelay() const override { return block.totalDelay(); }
    int32_t RT_CALL calcShowCount(float ms) const override { return block.calcShowCount(ms); }
    int32_t RT_CALL hasUnsupportedFeatures() const override { return block.hasUnsupportedFeatures(); }
    void RT_CALL lines(sv::LineSink& out) const override {
        guarded(0, [&] {
            std::vector<sv::Line> list;
            for (const auto& l : block.lines()) {
                list.push_back({l.baselineY, l.left, l.advance, l.charBegin, l.charEnd});
            }
            out.lines(list.data(), static_cast<uint32_t>(list.size()));
            return 0;
        });
    }

    TextBlock block;

private:
    bool doBuild(sv::Str text, const sv::Params& in, sv::Eval* eval) {
        sv::Params p;
        sv::initParams(p);
        readStruct(p, &in, in.structSize);

        TextBlock::Params q;
        q.mode = p.mode;
        q.width = p.width;
        q.height = p.height;
        q.hAlign = p.hAlign;
        q.vAlign = p.vAlign;
        q.lineSpacing = p.lineSpacing;
        q.breakStrategy = p.breakStrategy;
        q.writingMode = p.writingMode;
        q.direction = p.direction;
        q.fontChain = toStrings(p.fontChain, p.fontChainCount);
        q.locale = toString(p.locale);
        q.alignBasis = p.alignBasis;
        q.linePitch = p.linePitch;
        q.renderScale = p.renderScale;
        q.textScale = p.textScale;
        q.measureOnly = p.measureOnly != 0;
        q.autoSpace = p.autoSpace;

        const uint32_t stride = (p.styles && p.styleCount > 0) ? p.styles->structSize : 0;
        for (uint32_t i = 0; stride > 0 && i < p.styleCount; ++i) {
            sv::Style s;
            sv::initStyle(s);
            readStruct(s, reinterpret_cast<const char*>(p.styles) + static_cast<size_t>(stride) * i, stride);
            BlockStyle& d = q.styles[toString(s.name)];
            d.fontSize = s.fontSize;
            d.fontWeight = s.fontWeight;
            d.italic = s.italic != 0;
            d.letterSpacing = s.letterSpacing;
            d.wordSpacing = s.wordSpacing;
            d.fontWidth = s.fontWidth;
            d.scaleX = s.scaleX;
            d.skewX = s.skewX;
            d.draw.clear();
            for (uint32_t k = 0; s.draws && k < s.drawCount; ++k) {
                const sv::Draw& w = s.draws[k];
                BlockDraw draw;
                draw.type = w.type;
                draw.color = w.color;
                draw.x = w.x;
                draw.y = w.y;
                draw.width = w.width;
                draw.join = w.join;
                d.draw.push_back(draw);
            }
        }

        struct Sink final : sv::TextSink {
            std::string* out = nullptr;
            void RT_CALL set(sv::Str s) override { *out = toString(s); }
        };
        TextBlock::Eval callback;
        if (eval) {
            callback = [eval](const std::string& name, std::string& out) {
                Sink sink;
                sink.out = &out;
                return eval->eval(toStr(name), sink) != 0;
            };
        }
        return block.build(toString(text), q, callback);
    }
};

class AtlasImpl final : public sv::Atlas {
public:
    AtlasImpl(int pageSize, int maxPages) : atlas(pageSize, maxPages) {}

    void RT_CALL release() override { delete this; }
    void RT_CALL clear() override { atlas.clear(); }
    int32_t RT_CALL add(const sv::Block& b) override {
        return guarded(0, [&] { return int32_t(atlas.add(static_cast<const BlockImpl&>(b).block)); });
    }
    void RT_CALL commit(sv::UploadSink& out) override {
        guarded(0, [&] {
            atlas.commit([&out](int page, int x, int y, int w, int h, const uint32_t* argb, int pitch) {
                out.upload(page, x, y, w, h, argb, pitch);
            });
            return 0;
        });
    }
    void RT_CALL quads(const sv::Block& b, int32_t count, sv::QuadSink& out) const override {
        guarded(0, [&] {
            std::vector<GlyphQuad> list;
            static_cast<const BlockImpl&>(b).block.quads(atlas, count, list);
            std::vector<sv::Quad> qs;
            qs.reserve(list.size());
            for (const auto& q : list) {
                qs.push_back({q.page, q.srcX, q.srcY, q.srcW, q.srcH, q.dstX, q.dstY, q.dstW, q.dstH,
                              q.displayIndex, q.charIndex, q.delayMs});
            }
            out.quads(qs.data(), static_cast<uint32_t>(qs.size()));
            return 0;
        });
    }
    int32_t RT_CALL pageCount() const override { return atlas.pageCount(); }
    int32_t RT_CALL pageSize() const override { return atlas.pageSize(); }
    const uint32_t* RT_CALL pagePixels(int32_t page) const override { return atlas.pagePixels(page); }

private:
    GlyphAtlas atlas;
};

class ServiceImpl final : public sv::Service {
public:
    explicit ServiceImpl(const TextServiceOptions& o) : options(o) {}

    uint32_t RT_CALL version() const override { return sv::VERSION; }
    uint32_t RT_CALL flags() const override {
        return (options.threadSafe ? sv::FLAG_THREAD_SAFE : 0)
             | ((options.sharedFonts || !options.backend) ? sv::FLAG_FONT_DATA : 0);
    }
    sv::FontSet* RT_CALL createFontSet() override {
        return guarded<sv::FontSet*>(nullptr, [&]() -> sv::FontSet* {
            auto set = options.sharedFonts;
            if (!set) {
                set = richtext::FontSet::create(options.backend);
                if (options.loader) set->setLoader(options.loader);
            }
            return new FontSetImpl(std::move(set));
        });
    }
    sv::Block* RT_CALL createBlock(sv::FontSet& fonts) override {
        return guarded<sv::Block*>(nullptr, [&]() -> sv::Block* {
            return new BlockImpl(static_cast<FontSetImpl&>(fonts).set);
        });
    }
    sv::Atlas* RT_CALL createAtlas(int32_t pageSize, int32_t maxPages) override {
        return guarded<sv::Atlas*>(nullptr, [&]() -> sv::Atlas* { return new AtlasImpl(pageSize, maxPages); });
    }

private:
    const TextServiceOptions options;
};

} // namespace

std::shared_ptr<service::Service> createTextService(const TextServiceOptions& options) {
    return std::make_shared<ServiceImpl>(options);
}

} // namespace richtext
