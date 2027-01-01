/**
 * FontManager.cpp
 * 
 * フォント管理クラスの実装
 */

#include "richtext/FontManager.hpp"
#include "richtext/FontFace.hpp"
#include "richtext/GlyphwareBackend.hpp"

#include <minikin/Font.h>
#include <minikin/FontFamily.h>
#include <minikin/FontCollection.h>
#include <minikin/LocaleList.h>

#include <cstdio>
#include <stdexcept>

namespace richtext {

// ----------------------------------------------------------------------------
// FontManager 実装
// ----------------------------------------------------------------------------

FontManager& FontManager::instance() {
    static FontManager instance;
    return instance;
}

FontManager::FontManager()
    : tables_(std::make_shared<Tables>())
    , loader_(std::make_shared<LoaderSlot>())
{
}

FontManager::~FontManager() {
    terminate();
}

FontDataBuffer FontManager::LoaderSlot::load(const std::string& name) {
    FontDataLoader fn;
    {
        std::lock_guard<std::mutex> lock(mutex);
        fn = loader;
    }
    if (!fn) return nullptr;
    auto data = fn(name);
    if (!data || data->empty()) return nullptr;
    return data;
}

bool FontManager::initialize() {
    std::lock_guard<std::mutex> lock(mutex_);
    return initializeLocked();
}

bool FontManager::initializeLocked() {
    if (initialized_) {
        return true;
    }

    // バックエンド未注入なら既定（glyphware）を用意する
    if (!backend_) {
#ifdef RICHTEXT_USE_GLYPHWARE
        // ローダーはここで束ねずに呼び出し時に引くこと。
        // initialize() の後に setFontDataLoader() されても効くようにするため。
        backend_ = std::make_shared<GlyphwareFontBackend>(
            [slot = loader_](const std::string& name) { return slot->load(name); });
#else
        fprintf(stderr, "No font backend: build with RICHTEXT_USE_GLYPHWARE "
                        "or call setFontBackend() before initialize()\n");
        return false;
#endif
    }

    initialized_ = true;
    return true;
}

void FontManager::terminate() {
    // 表と backend はロックの外で解放する（フォントの解放がホストのコードを呼ぶことがある）
    std::shared_ptr<const Tables> tables;
    std::shared_ptr<FontBackend> backend;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        tables = std::move(tables_);
        tables_ = std::make_shared<Tables>();
        localeIds_.clear();
        backend = std::move(backend_);
        backend_.reset();
        initialized_ = false;
        revision_.fetch_add(1, std::memory_order_release);
    }
    setFontDataLoader(nullptr);
    // フォント → バックエンドの順に解放
    tables.reset();
    backend.reset();
}

void FontManager::setFontBackend(std::shared_ptr<FontBackend> backend) {
    std::lock_guard<std::mutex> lock(mutex_);
    backend_.swap(backend);
}

std::shared_ptr<FontBackend> FontManager::getFontBackend() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return backend_;
}

void FontManager::setFontDataLoader(FontDataLoader loader) {
    std::lock_guard<std::mutex> lock(loader_->mutex);
    loader_->loader.swap(loader);
}

FontDataBuffer FontManager::loadFontBytes(const std::string& name) const {
    return loader_->load(name);
}

FontSnapshot FontManager::snapshot() const {
    FontSnapshot s;
    std::lock_guard<std::mutex> lock(mutex_);
    s.tables_ = tables_;
    return s;
}

bool FontManager::editTables(const std::function<bool(Tables&)>& edit) {
    std::shared_ptr<const Tables> old;  // ロックの外で解放する
    std::lock_guard<std::mutex> lock(mutex_);
    auto next = std::make_shared<Tables>(*tables_);
    if (!edit(*next)) return false;
    old = std::move(tables_);
    tables_ = std::move(next);
    revision_.fetch_add(1, std::memory_order_release);
    return true;
}

std::shared_ptr<FontFace> FontManager::loadFontFace(const std::string& fileName, int index) {
    std::shared_ptr<FontBackend> backend;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!initializeLocked()) return nullptr;
        backend = backend_;
    }
    if (!backend) return nullptr;
    auto face = backend->openFace(fileName, index);
    if (!face) return nullptr;
    return std::make_shared<FontFace>(fileName, std::move(face), index);
}

bool FontManager::registerFont(const std::string& fileName,
                               const std::string& name,
                               int index) {
    // 既に登録済みなら上書き。開けなければ前の登録も消す
    const auto remove = [&] {
        editTables([&](Tables& t) { return t.fonts.erase(name) > 0; });
    };

    try {
        auto fontFace = loadFontFace(fileName, index);
        if (!fontFace) {
            fprintf(stderr, "Failed to open font '%s'\n", fileName.c_str());
            remove();
            return false;
        }
        FontEntry entry;
        entry.face = fontFace;
        entry.weight = 400;
        entry.slant = minikin::FontStyle::Slant::UPRIGHT;
        return editTables([&](Tables& t) {
            t.fonts[name].assign(1, entry);
            return true;
        });
    } catch (const std::exception& e) {
        fprintf(stderr, "Failed to register font '%s': %s\n", name.c_str(), e.what());
        remove();
        return false;
    }
}

bool FontManager::registerVariableFont(const std::string& fileName,
                                        const std::string& name,
                                        uint16_t weight,
                                        bool italic,
                                        int index) {
    return registerStyled(fileName, name, weight, italic, index, true);
}

bool FontManager::registerFontStyle(const std::string& fileName,
                                    const std::string& name,
                                    uint16_t weight,
                                    bool italic,
                                    int index) {
    return registerStyled(fileName, name, weight, italic, index, false);
}

bool FontManager::registerStyled(const std::string& fileName,
                                 const std::string& name,
                                 uint16_t weight,
                                 bool italic,
                                 int index,
                                 bool variableOnly) {
    try {
        auto fontFace = loadFontFace(fileName, index);
        if (!fontFace) {
            fprintf(stderr, "Failed to open font '%s'\n", fileName.c_str());
            return false;
        }
        if (variableOnly && !fontFace->isVariableFont()) {
            fprintf(stderr, "Font '%s' is not a variable font\n", fileName.c_str());
            return false;
        }

        // wght 軸 + ital 軸を設定（バリアブルフォントでなければ何もしない）
        std::vector<minikin::FontVariation> variations;
        variations.emplace_back(0x77676874 /* wght */, static_cast<float>(weight));
        if (italic) {
            variations.emplace_back(0x6974616C /* ital */, 1.0f);
        }
        fontFace->setVariations(variations);

        FontEntry entry;
        entry.face = fontFace;
        entry.weight = weight;
        entry.slant = italic ? minikin::FontStyle::Slant::ITALIC
                             : minikin::FontStyle::Slant::UPRIGHT;
        return editTables([&](Tables& t) {
            auto& entries = t.fonts[name];
            for (auto& e : entries) {
                if (e.weight == entry.weight && e.slant == entry.slant) {
                    e = entry;
                    return true;
                }
            }
            entries.push_back(entry);
            return true;
        });
    } catch (const std::exception& e) {
        fprintf(stderr, "Failed to register font '%s' with style: %s\n", name.c_str(), e.what());
        return false;
    }
}

bool FontManager::unregisterFont(const std::string& name) {
    return editTables([&](Tables& t) { return t.fonts.erase(name) > 0; });
}

std::shared_ptr<FontFace> FontSnapshot::getFont(const std::string& name) const {
    if (!tables_) return nullptr;
    const auto& fonts = tables_->fonts;
    // 登録名で完全一致
    auto it = fonts.find(name);
    if (it != fonts.end() && !it->second.empty()) {
        return it->second[0].face;
    }
    // フォントファイルの family / "family Style" でフォールバック検索
    for (const auto& kv : fonts) {
        for (const auto& entry : kv.second) {
            if (!entry.face) continue;
            const auto& fam = entry.face->getFamilyName();
            const auto& sty = entry.face->getStyleName();
            if (!fam.empty() && fam == name) return entry.face;
            if (!fam.empty() && !sty.empty() &&
                fam.size() + 1 + sty.size() == name.size() &&
                name.compare(0, fam.size(), fam) == 0 &&
                name[fam.size()] == ' ' &&
                name.compare(fam.size() + 1, sty.size(), sty) == 0) {
                return entry.face;
            }
        }
    }
    return nullptr;
}

std::shared_ptr<minikin::FontCollection> FontSnapshot::createCollection(
    const std::vector<std::string>& names) const {

    if (names.empty() || !tables_) {
        return nullptr;
    }
    const auto& table = tables_->fonts;

    auto matchesFaceName = [](const FontEntry& entry, const std::string& query) {
        if (!entry.face) return false;
        const auto& fam = entry.face->getFamilyName();
        const auto& sty = entry.face->getStyleName();
        if (!fam.empty() && fam == query) return true;
        if (!fam.empty() && !sty.empty() &&
            fam.size() + 1 + sty.size() == query.size() &&
            query.compare(0, fam.size(), fam) == 0 &&
            query[fam.size()] == ' ' &&
            query.compare(fam.size() + 1, sty.size(), sty) == 0) {
            return true;
        }
        return false;
    };

    std::vector<std::shared_ptr<minikin::FontFamily>> families;

    for (const auto& name : names) {
        std::vector<minikin::Font> fonts;

        // 1. 登録名で完全一致
        auto it = table.find(name);
        if (it != table.end() && !it->second.empty()) {
            for (const auto& entry : it->second) {
                fonts.push_back(
                    minikin::Font::Builder(entry.face)
                        .setWeight(entry.weight)
                        .setSlant(entry.slant)
                        .build());
            }
        } else {
            // 2. フォントファイル内の family / "family Style" 名でフォールバック
            for (const auto& kv : table) {
                for (const auto& entry : kv.second) {
                    if (!matchesFaceName(entry, name)) continue;
                    fonts.push_back(
                        minikin::Font::Builder(entry.face)
                            .setWeight(entry.weight)
                            .setSlant(entry.slant)
                            .build());
                }
            }
        }

        if (fonts.empty()) {
            fprintf(stderr, "Font not found: %s\n", name.c_str());
            continue;
        }

        auto family = std::make_shared<minikin::FontFamily>(std::move(fonts));
        families.push_back(family);
    }

    if (families.empty()) {
        return nullptr;
    }

    return std::make_shared<minikin::FontCollection>(families);
}

std::shared_ptr<minikin::FontCollection> FontSnapshot::getCollection(
    const std::string& collectionName) const {
    if (!tables_) return nullptr;
    auto it = tables_->collections.find(collectionName);
    return it == tables_->collections.end() ? nullptr : it->second;
}

std::shared_ptr<minikin::FontCollection> FontSnapshot::resolve(const std::string& name) const {
    // 名前付きコレクションを優先参照（フォールバックチェーン付き）
    auto collection = getCollection(name);
    return collection ? collection : createCollection({name});
}

std::shared_ptr<FontFace> FontManager::getFont(const std::string& name) const {
    return snapshot().getFont(name);
}

std::shared_ptr<minikin::FontCollection> FontManager::createCollection(
    const std::vector<std::string>& names) {
    return snapshot().createCollection(names);
}

std::shared_ptr<minikin::FontCollection> FontManager::getCollection(
    const std::string& collectionName) const {
    return snapshot().getCollection(collectionName);
}

bool FontManager::registerCollection(const std::string& collectionName,
                                     const std::vector<std::string>& fontNames) {
    auto collection = createCollection(fontNames);
    if (!collection) {
        return false;
    }
    return editTables([&](Tables& t) {
        t.collections[collectionName] = collection;
        return true;
    });
}

bool FontManager::unregisterCollection(const std::string& collectionName) {
    return editTables([&](Tables& t) { return t.collections.erase(collectionName) > 0; });
}

uint32_t FontManager::registerLocale(const std::string& locale) {
    std::lock_guard<std::mutex> lock(mutex_);

    // 既に登録済みならそのIDを返す
    auto it = localeIds_.find(locale);
    if (it != localeIds_.end()) {
        return it->second;
    }
    
    // minikin に登録
    uint32_t id = minikin::registerLocaleList(locale);
    localeIds_[locale] = id;
    
    return id;
}

uint32_t FontManager::getLocaleId(const std::string& locale) const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = localeIds_.find(locale);
    if (it == localeIds_.end()) {
        return 0;
    }
    return it->second;
}

} // namespace richtext
