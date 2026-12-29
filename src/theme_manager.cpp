// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#include "theme_manager.hpp"
#include "binding.hpp"
#include "characters/catalog.hpp"
#include "platform.hpp"

#include <QCryptographicHash>
#include <QFile>
#include <QImage>
#include <QSaveFile>
#include <algorithm>
#include <condition_variable>
#include <cstdlib>
#include <deque>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <thread>

namespace aigirl {
namespace {

namespace fs=std::filesystem;
using nlohmann::json;
constexpr unsigned algorithm_version=2;

json read_json(const fs::path& file,std::uintmax_t maximum=4*1024*1024) {
    if (file.empty()) return {};
    std::error_code ec;
    if (fs::file_size(file,ec)>maximum || ec) return {};
    std::ifstream input(file);
    return json::parse(input,nullptr,false);
}

bool write_json(const fs::path& file,const json& data) {
    auto parent=file.parent_path();
    std::error_code ec;
    if (!parent.empty()) fs::create_directories(parent,ec);
    if (ec) return false;
    const auto path=path_utf8(file);
    const auto content=data.dump(2)+'\n';
    QSaveFile out(QString::fromUtf8(path.data(), static_cast<qsizetype>(path.size())));
    if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
    if (out.write(content.data(), static_cast<qint64>(content.size())) != static_cast<qint64>(content.size())) {
        out.cancelWriting();
        return false;
    }
    if (!out.commit()) return false;
    QFile::setPermissions(QString::fromUtf8(path.data(), static_cast<qsizetype>(path.size())),
                          QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    return true;
}

using Drafts=std::map<std::string,PaletteDraft>;

Drafts read_drafts(const json& values) {
    Drafts result;
    if (values.is_object()) for (auto it=values.begin();it!=values.end();++it) {
        if (auto parsed=draft_from_json(*it)) result.emplace(it.key(),*parsed);
    }
    return result;
}

PaletteAnalysis analyze_file(const fs::path& file,const json& cache) {
    std::error_code ec;
    const auto size=fs::file_size(file,ec);
    if (ec||size>32*1024*1024) return {};
    std::ifstream stream(file,std::ios::binary);
    std::vector<unsigned char> bytes(size);
    if (!stream.read(reinterpret_cast<char*>(bytes.data()),bytes.size())) return {};
    const QByteArray digest=QCryptographicHash::hash(
        QByteArrayView(reinterpret_cast<const char*>(bytes.data()), static_cast<qsizetype>(bytes.size())),
        QCryptographicHash::Sha256).toHex();
    const std::string hash(digest.constData(), static_cast<size_t>(digest.size()));
    if (cache.is_object() && cache.contains("hash") && cache["hash"]==hash &&
        cache.contains("draft") && cache.contains("candidates") && cache["candidates"].is_array()) {
        if (const auto draft=draft_from_json(cache["draft"])) {
            PaletteAnalysis cached{hash,{},*draft};
            for (const auto& value:cache["candidates"]) {
                if (value.is_string()) if (auto color=parse_color(value.get<std::string>())) cached.candidates.push_back(*color);
            }
            if (!cached.candidates.empty() && cached.candidates.size()<=8) return cached;
        }
    }

    QImage img;
    PaletteAnalysis result;
    if (img.loadFromData(bytes.data(), static_cast<int>(bytes.size()))) result=analyze_sprite(img);
    if (!result.candidates.empty()) {
        result.hash=hash;
        // Match the refresh/restart representation exactly.
        result.draft=*draft_from_json(draft_to_json(result.draft));
        for (auto& color:result.candidates) color=*parse_color(color_hex(color));
    }
    return result;
}

} // namespace

std::filesystem::path aigirl_asset(std::string_view filename) {
    std::error_code ec;
    std::vector<fs::path> roots;
#ifdef __APPLE__
    if (const auto res = macos_bundle_resources_dir(); !res.empty()) {
        roots.push_back(res / "assets");
        roots.push_back(res);
    }
#endif
    const auto self = current_executable_path();
    if (!self.empty()) {
        const auto beside = self.parent_path();
        const auto root = self.parent_path().parent_path();
        roots.push_back(beside / "assets");
        roots.push_back(beside);
        roots.push_back(root / "assets");
        roots.push_back(root);
    }
    roots.emplace_back("assets");
    roots.emplace_back(".");
#ifdef __APPLE__
    roots.push_back(macos_app_support_dir() / "assets");
#endif
    for (const auto& root:roots)
        if (const auto path=root/filename; fs::is_regular_file(path,ec)) return path;
    return {};
}

bool export_palette(const fs::path& path,const PaletteDraft& draft) {
    return write_json(path,{{"format","aigirl-palette"},{"version",1},{"palette",draft_to_json(draft)}});
}

std::optional<PaletteDraft> import_palette(const fs::path& path) {
    const auto doc=read_json(path,128*1024);
    if (!doc.is_object() || !doc.contains("format") || doc["format"]!="aigirl-palette" ||
        !doc.contains("version") || doc["version"]!=1 || !doc.contains("palette")) return std::nullopt;
    return draft_from_json(doc["palette"]);
}

struct ThemeManager::Storage {
    struct Request { std::string key; bool force; };
    fs::path personal_file,cache_file;
    Drafts authors,custom;
    std::map<std::string,PaletteAnalysis> results;
    std::set<std::string> pending;
    std::mutex mutex;
    std::condition_variable wake;
    std::deque<Request> requests;
    std::map<std::string,PaletteAnalysis> ready;
    bool stopping{false};
    std::thread worker;

    Storage(fs::path directory, fs::path author_file) {
        if (directory.empty()) directory=get_config_path().parent_path();
        if (author_file.empty()) author_file=aigirl_asset("themes.json");
        const char* no_config = std::getenv("AIGIRL_NO_CONFIG");
        if (!(no_config && std::string_view(no_config)=="1")) {
            personal_file=directory/"palettes.json";
            cache_file=directory/"palette-cache.json";
        }
        authors=read_drafts(read_json(author_file));
        const auto user=read_json(personal_file);
        if (user.is_object()&&user.contains("palettes")) custom=read_drafts(user["palettes"]);
        worker=std::thread([this]{ run(); });
    }

    ~Storage() {
        {
            const std::lock_guard lock(mutex);
            stopping=true;
        }
        wake.notify_all();
        if (worker.joinable()) worker.join();
    }

    void run() {
        auto cache=read_json(cache_file);
        if (!cache.is_object()||!cache.contains("version")||cache["version"]!=algorithm_version ||
            !cache.contains("entries")||!cache["entries"].is_object())
            cache={{"version",algorithm_version},{"entries",json::object()}};

        while (true) {
            Request request;
            {
                std::unique_lock lock(mutex);
                wake.wait(lock,[&]{return stopping || !requests.empty();});
                if (stopping) break;
                request=std::move(requests.front());
                requests.pop_front();
            }
            auto& entries=cache["entries"];
            const auto prior=entries.contains(request.key)?entries[request.key]:json{};
            const auto dir=character_sprite_directory(request.key);
            auto analyzed=analyze_file(sprite_frame_path(dir,"idle"),request.force?json{}:prior);
            if (!analyzed.candidates.empty()) {
                auto colors=json::array();
                for (auto color:analyzed.candidates) colors.push_back(color_hex(color));
                const json next={{"hash",analyzed.hash},{"draft",draft_to_json(analyzed.draft)},{"candidates",std::move(colors)}};
                if (next!=prior) {
                    entries[request.key]=next;
                    if (!cache_file.empty()) write_json(cache_file,cache);
                }
            } else if (entries.erase(request.key) && !cache_file.empty()) {
                write_json(cache_file,cache);
            }
            const std::lock_guard lock(mutex);
            ready.insert_or_assign(request.key,std::move(analyzed));
        }
    }
};

ThemeManager::ThemeManager(fs::path config_directory,fs::path author_file)
    : storage_(std::make_unique<Storage>(std::move(config_directory),std::move(author_file))) {}
ThemeManager::~ThemeManager()=default;

void ThemeManager::select_character(std::string key) {
    if (active_==key) return;
    active_=std::move(key);
    request_analysis(active_);
    dirty_=true;
}
void ThemeManager::preview_character(std::string key) {
    if (preview_==key) return;
    preview_=std::move(key);
    request_analysis(preview_);
    dirty_=true;
}
void ThemeManager::set_appearance(const AppearanceConfig& a) {
    if (appearance_==a) return;
    appearance_=a;
    if (a.mode==ThemeMode::Fixed) request_analysis(a.fixed_character);
    dirty_=true;
}

void ThemeManager::request_analysis(const std::string& key,bool regenerate) {
    if (key.empty()||storage_->pending.contains(key)||(!regenerate&&storage_->results.contains(key))) return;
    storage_->pending.insert(key);
    {
        const std::lock_guard lock(storage_->mutex);
        storage_->requests.push_back({key,regenerate});
    }
    storage_->wake.notify_one();
}

bool ThemeManager::tick(double time,bool visible) {
    {
        const std::lock_guard lock(storage_->mutex);
        for (auto& [key,value]:storage_->ready) {
            storage_->pending.erase(key);
            storage_->results.insert_or_assign(key,std::move(value));
            dirty_=true;
        }
        storage_->ready.clear();
    }
    const bool recompute=std::exchange(dirty_,false);
    if (recompute) {
        const auto chosen=!preview_.empty()?preview_:appearance_.mode==ThemeMode::Neutral?std::string{}:
                          appearance_.mode==ThemeMode::Fixed?appearance_.fixed_character:active_;
        const bool wait=analysis_pending(chosen) && !analysis(chosen) &&
                        !storage_->authors.contains(chosen) && !has_custom(chosen);
        if (!wait) {
            theme_character_=chosen;
            const auto next=character_palette(theme_character_);
            if (next!=target_) {
                target_=next;
                from_=current_;
                transition_start_=time;
            }
        }
    }
    if (transition_start_<0) return recompute;
    if (!visible||!appearance_.animate||appearance_.power_save||time-transition_start_>=.4) {
        current_=target_;
        transition_start_=-1;
    } else {
        const auto p=std::clamp((time-transition_start_)/.4,0.,1.);
        current_=interpolate_palette(from_,target_,p*p*(3-2*p));
    }
    return true;
}

const PaletteAnalysis* ThemeManager::analysis(const std::string& key) const {
    auto it=storage_->results.find(key);
    return it!=storage_->results.end()?&it->second:nullptr;
}
bool ThemeManager::analysis_pending(const std::string& key) const { return storage_->pending.contains(key); }
PaletteDraft ThemeManager::original(const std::string& key) const {
    if (auto it=storage_->authors.find(key);it!=storage_->authors.end()) return it->second;
    if (const auto* found=analysis(key)) return found->draft;
    return {};
}
PaletteDraft ThemeManager::editable(const std::string& key) const {
    if (auto it=storage_->custom.find(key);it!=storage_->custom.end()) return it->second;
    return original(key);
}
Palette ThemeManager::character_palette(const std::string& key) const {
    return key.empty()?neutral_palette():generate_palette(editable(key));
}
bool ThemeManager::has_custom(const std::string& key) const { return storage_->custom.contains(key); }

bool ThemeManager::save_custom(const std::string& key,const std::optional<PaletteDraft>& draft) {
    if (key.empty()) return false;
    auto values=storage_->custom;
    if (draft) values.insert_or_assign(key,*draft_from_json(draft_to_json(*draft)));
    else values.erase(key);
    auto palettes=json::object();
    for (const auto& [id,value]:values) palettes[id]=draft_to_json(value);
    if (!storage_->personal_file.empty()&&!write_json(storage_->personal_file,{{"version",1},{"palettes",palettes}}))
        return false;
    storage_->custom=std::move(values);
    dirty_=true;
    return true;
}

} // namespace aigirl
