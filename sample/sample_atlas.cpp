/**
 * 描画用コア (richtext/TextBlock.hpp) の最小のサンプル
 *
 *   sample_atlas <フォントファイル> [出力.ppm]
 *
 * 文章を組み、アトラスの画像と矩形リストだけを使って 1 枚の絵に並べる。
 * 実際の利用側では、commit のコールバックがテクスチャの更新、最後のループが四角形の描画になる。
 */

#include "richtext/TextBlock.hpp"

#include <cstdio>
#include <fstream>
#include <iterator>

static richtext::FontBytes loadFile(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return nullptr;
    return std::make_shared<std::vector<uint8_t>>(std::istreambuf_iterator<char>(f),
                                                  std::istreambuf_iterator<char>());
}

int main(int argc, char** argv) {
    if (argc < 2) {
        std::printf("usage: sample_atlas <font> [out.ppm]\n");
        return 1;
    }

    // フォントの組を作る
    auto fonts = richtext::FontSet::create();
    fonts->setLoader(loadFile);
    if (!fonts->addFont("main", argv[1])) return 1;
    fonts->setDefaultChain({"main"});

    // 組む
    richtext::TextBlock::Params params;
    params.width = 420;
    params.height = 130;
    params.locale = "ja_JP";
    auto& style = params.styles["default"];
    style.fontSize = 34;
    style.draw = {{richtext::BlockDraw::Stroke, 0xFF1B2A41, 0, 0, 5},
                  {richtext::BlockDraw::Fill, 0xFFFFFFFF, 0, 0, 0}};
    richtext::TextBlock block(fonts);
    block.build("Hello, <eval name='who' alt='?'/>\n<color value=0xFFFF6B5E>red</color> and <u>underline</u>",
                params, [](const std::string& name, std::string& out) {
                    if (name != "who") return false;
                    out = "world";
                    return true;
                });

    // アトラスに載せる
    richtext::GlyphAtlas atlas(512, 4);
    if (!atlas.add(block)) std::printf("atlas is full\n");
    atlas.commit([](int page, int x, int y, int w, int h, const uint32_t*, int) {
        std::printf("upload page %d: %d,%d %dx%d\n", page, x, y, w, h);
    });

    // 並べる
    const int W = 440, H = 150;
    std::vector<uint32_t> screen(W * H, 0x6080A0);
    std::vector<richtext::GlyphQuad> quads;
    block.quads(atlas, -1, quads);
    for (const auto& q : quads) {
        for (int y = 0; y < q.srcH; ++y) {
            for (int x = 0; x < q.srcW; ++x) {
                const int dx = 10 + static_cast<int>(q.dstX + 0.5f) + x;
                const int dy = 10 + static_cast<int>(q.dstY + 0.5f) + y;
                if (dx < 0 || dy < 0 || dx >= W || dy >= H) continue;
                const uint32_t s = atlas.pagePixels(q.page)[(q.srcY + y) * atlas.pageSize() + q.srcX + x];
                const uint32_t a = s >> 24;
                uint32_t& d = screen[dy * W + dx];
                uint32_t out = 0;
                for (int shift = 0; shift < 24; shift += 8) {
                    out |= ((((s >> shift) & 255) * a + ((d >> shift) & 255) * (255 - a)) / 255) << shift;
                }
                d = out;
            }
        }
    }
    std::printf("%d characters, %zu quads\n", block.charCount(), quads.size());

    if (argc > 2) {
        std::ofstream f(argv[2], std::ios::binary);
        f << "P6\n" << W << " " << H << "\n255\n";
        for (uint32_t c : screen) f.put(char(c >> 16)).put(char(c >> 8)).put(char(c));
    }
    return 0;
}
