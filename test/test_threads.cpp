/**
 * 複数のスレッドから同時に使うテスト
 *
 *   test_threads <フォント> <別のフォント> [カラー絵文字フォント] [可変フォント]
 *
 * 1 スレッドで作った結果（位置・文字セルの画素）を正解にし、多数のスレッドで同時に組んだ
 * 結果が一致することを確かめる。文字の大きさ・字幅・外観をスレッドごとに変え、その間も
 * フォントの登録・解除・別の組の作成と破棄を続ける。
 */

#include "richtext/TextBlock.hpp"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <thread>

using namespace richtext;

namespace {

std::atomic<int> failures{0};

void check(bool ok, const char* what) {
    if (ok) return;
    if (failures.fetch_add(1) < 20) std::printf("FAILED: %s\n", what);
}

FontBytes loadFile(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return nullptr;
    return std::make_shared<std::vector<uint8_t>>(std::istreambuf_iterator<char>(f),
                                                  std::istreambuf_iterator<char>());
}

/// 位置と画素のハッシュ（アトラスの中の位置は含めない）
uint64_t digest(const TextBlock& block) {
    GlyphAtlas atlas(1024, 8);
    check(atlas.add(block), "atlas.add");
    std::vector<GlyphQuad> quads;
    block.quads(atlas, -1, quads);
    uint64_t h = 1469598103934665603ull;
    auto mix = [&](uint64_t v) { h = (h ^ v) * 1099511628211ull; };
    mix(static_cast<uint64_t>(block.charCount()));
    for (const auto& q : quads) {
        mix(static_cast<uint64_t>(static_cast<int64_t>(q.dstX * 64)));
        mix(static_cast<uint64_t>(static_cast<int64_t>(q.dstY * 64)));
        mix(static_cast<uint64_t>(q.charIndex));
        for (int y = 0; y < q.srcH; ++y)
            for (int x = 0; x < q.srcW; ++x)
                mix(atlas.pagePixels(q.page)[(q.srcY + y) * atlas.pageSize() + q.srcX + x]);
    }
    return h;
}

struct Case {
    TextBlock::Params params;
    std::string text;
    uint64_t expected = 0;
};

} // namespace

int main(int argc, char** argv) {
    if (argc < 3) {
        std::printf("usage: test_threads <font> <other font> [emoji font] [variable font]\n");
        return 1;
    }
    std::vector<FontBytes> bytes;
    for (int i = 1; i < argc; ++i) {
        bytes.push_back(loadFile(argv[i]));
        if (!bytes.back()) return std::printf("cannot read %s\n", argv[i]), 1;
    }

    auto makeSet = [&] {
        auto set = FontSet::create();
        check(set->addFont("main", bytes[0]), "addFont main");
        check(set->addFont("other", bytes[1]), "addFont other");
        std::vector<std::string> chain{"main"};
        if (bytes.size() > 2) { set->addFont("emoji", bytes[2]); chain.push_back("emoji"); }
        if (bytes.size() > 3) set->addFont("var", bytes[3]);
        set->addCollection("named", {"other", "main"});
        set->setDefaultChain(chain);
        return set;
    };
    auto shared = makeSet();

    std::vector<Case> cases;
    for (int i = 0; i < 24; ++i) {
        Case c;
        c.params.width = 300;
        c.params.height = 200;
        c.params.locale = (i & 1) ? "ja_JP" : "en_US";
        c.params.writingMode = (i % 6 == 5) ? 1 : 0;
        BlockStyle s;
        s.fontSize = 14.0f + static_cast<float>(i) * 2.5f;
        s.fontWidth = (i % 3 == 0) ? 100.0f : (i % 3 == 1) ? 80.0f : 90.0f;
        s.draw = {{BlockDraw::Stroke, 0xFF203040, 0, 0, 1.0f + static_cast<float>(i % 4)},
                  {BlockDraw::Fill, 0xFFFFFFFFu - static_cast<uint32_t>(i) * 0x0102u, 0, 0, 0}};
        c.params.styles["default"] = s;
        if (bytes.size() > 3 && i % 4 == 1) c.params.fontChain = {"var", "main"};
        c.text = "Text \xE6\x96\x87\xE5\xAD\x97 <font face='named'>named</font> <b>Bold</b> "
                 "<ruby text='r'>A</ruby> \xF0\x9F\x8E\x89 " + std::to_string(i);
        cases.push_back(c);
    }
    for (auto& c : cases) {
        TextBlock b(shared);
        check(b.build(c.text, c.params), "build");
        check(b.charCount() > 0, "charCount");
        c.expected = digest(b);
    }

    // 組むスレッド。半分は共有の組、半分は自分の組を使う
    std::atomic<bool> stop{false};
    std::atomic<int> builds{0};
    std::vector<std::thread> threads;
    for (int t = 0; t < 8; ++t) {
        threads.emplace_back([&, t] {
            auto set = (t & 1) ? makeSet() : shared;
            for (int n = t; !stop; ++n) {
                const Case& c = cases[static_cast<size_t>(n) % cases.size()];
                TextBlock b(set);
                check(b.build(c.text, c.params), "build (threads)");
                check(digest(b) == c.expected, "result differs from the single-threaded one");
                if (t == 1 && n % 20 == 0) set = makeSet();
                ++builds;
            }
        });
    }
    // 登録を変え続けるスレッド（同じ中身で登録し直すので、結果は変わらない）
    threads.emplace_back([&] {
        int n = 0;
        while (!stop) {
            shared->addFont("main", bytes[0]);
            shared->addFont("extra", bytes[1]);
            shared->addCollection("named", {"other", "main"});
            shared->removeFont("extra");
            auto other = makeSet();
            other->clear();
            check(!TextBlock(other).build("x", {}), "build after clear");
            ++n;
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        std::printf("registrations: %d\n", n);
    });

    std::this_thread::sleep_for(std::chrono::seconds(10));
    stop = true;
    for (auto& t : threads) t.join();

    // 登録し直した後に、解放したフォントのセルを取り違えないこと
    {
        auto set = FontSet::create();
        GlyphAtlas atlas(1024, 8);
        TextBlock::Params p;
        p.width = 300;
        p.height = 100;
        p.fontChain = {"f"};
        int before = 0;
        for (int i = 0; i < 6; ++i) {
            set->addFont("f", bytes[static_cast<size_t>(i & 1)]);
            TextBlock b(set);
            check(b.build("A", p), "build (re-registered)");
            check(b.fontRevision() == set->revision(), "fontRevision");
            atlas.add(b);
            check(atlas.cellCount() == before + 1, "stale cell was reused for a new font");
            before = atlas.cellCount();
        }
    }

    std::printf("builds: %d, failures: %d\n", builds.load(), failures.load());
    return failures ? 2 : 0;
}
