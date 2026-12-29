#include "characters/catalog.hpp"
#include "characters/metadata.hpp"

#include <cstdlib>
#include <iostream>
#include <set>

using namespace aigirl;

#define CHECK(cond, msg)                                                           \
    do {                                                                           \
        if (!(cond)) {                                                             \
            std::cerr << "FAIL [" << __LINE__ << "]: " << (msg) << std::endl;      \
            return 1;                                                              \
        }                                                                          \
    } while (0)

int main(int argc, char** argv) {
    if (argc < 2) {
        std::cerr << "Usage: metadata-tests <models_metadata.json>\n";
        return 2;
    }
    const std::filesystem::path metadata_path(argv[1]);
    const auto entries = load_models_metadata_from_file(metadata_path);
    CHECK(entries.size() == 23, "Expected 23 model metadata entries");

    std::set<std::string> keys;
    std::set<std::string> ids;
    for (const auto& m : entries) {
        CHECK(!m.character_key.empty(), "character_key must not be empty");
        CHECK(!m.id.empty(), "id must not be empty");
        CHECK(!m.display_name.empty(), "display_name must not be empty");
        CHECK(!m.developer.empty(), "developer must not be empty");
        CHECK(!m.family.empty(), "family must not be empty");
        CHECK(!m.model_class.empty(), "model_class must not be empty");
        CHECK(!m.specialization.empty(), "specialization must not be empty");
        CHECK(!m.description.empty(), "description must not be empty");
        CHECK(!m.strengths.empty(), "strengths must not be empty");
        CHECK(keys.insert(m.character_key).second, "Duplicate character_key: " + m.character_key);
        CHECK(ids.insert(m.id).second, "Duplicate id: " + m.id);
    }

    // Verify date formatting (ISO 8601 -> Russian DD.MM.YYYY, null/invalid -> "Не указана").
    CHECK(format_release_date(std::string("2026-12-18")) == "18.12.2026", "Valid ISO date formatting");
    CHECK(format_release_date(std::string("2026-07-09")) == "09.07.2026", "Valid ISO date formatting (July)");
    CHECK(format_release_date(std::nullopt) == "Не указана", "Null date formatting");
    CHECK(format_release_date(std::string("invalid")) == "Не указана", "Invalid date formatting");
    CHECK(format_release_date(std::string("2026-13-01")) == "Не указана", "Out-of-range month formatting");

    // Verify developer logo icons.
    CHECK(std::string(developer_logo_icon("OpenAI", "GPT")) == "openai", "OpenAI icon");
    CHECK(std::string(developer_logo_icon("Google DeepMind", "Gemini")) == "google", "Google icon");
    CHECK(std::string(developer_logo_icon("Anthropic", "Claude")) == "anthropic", "Anthropic icon");
    CHECK(std::string(developer_logo_icon("DeepSeek", "DeepSeek")) == "deepseek", "DeepSeek icon");

    // Verify cached lookup via env override matches all expected characters.
#ifdef _WIN32
    _putenv_s("AIGIRL_MODELS_METADATA", argv[1]);
#else
    setenv("AIGIRL_MODELS_METADATA", argv[1], 1);
#endif
    for (const char* key : {"4-helium", "4-hydrogen", "4-carbon", "4-neon",
                            "6.3-astra", "6.2-astra", "6.2-sol", "6.1-sol", "6.1-terra",
                            "6-astra", "6-sol", "6-luna", "5.6-sol", "5.6-terra", "5.6-luna",
                            "claude-5.6-opus", "claude-5.6-sonnet", "claude-5.5-opus", "claude-5.5-sonnet",
                            "claude-5.5-haiku", "claude-5.2-fable",
                            "deepseek-v4-pro", "deepseek-v4.1-flash-1214"}) {
        const auto m = get_model_metadata(key);
        CHECK(m.character_key == key, std::string("Resolved key mismatch for ") + key);
        CHECK(!m.strengths.empty(), std::string("Strengths empty for ") + key);
    }

    const auto helium = get_model_metadata("4-helium");
    CHECK(helium.display_name == "Gemini 4 Helium", "Helium display_name");
    CHECK(helium.developer == "Google DeepMind", "Helium developer");
    CHECK(format_release_date(helium.release_date) == "18.12.2026", "Helium release_date");

    const auto unknown = get_model_metadata("nonexistent-model");
    CHECK(unknown.character_key == "nonexistent-model", "Fallback key");
    CHECK(format_release_date(unknown.release_date) == "Не указана", "Fallback null date");

    std::cout << "PASS: metadata-tests (" << entries.size() << " models verified)\n";
    return 0;
}
