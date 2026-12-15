#include "fogrescue/core/experiment_log.hpp"

#include <fstream>
#include <initializer_list>
#include <limits>
#include <nlohmann/json.hpp>
#include <sstream>
#include <string>
#include <utility>

#include "fogrescue/core/file_replace.hpp"

namespace fogrescue::core {
namespace {

using Json = nlohmann::json;

auto error_at(std::string const& path, std::string const& message) -> ExperimentLogError
{
    return ExperimentLogError(path + ": " + message);
}

auto parse_json_value(std::string_view text, std::string const& path) -> Json
{
    try {
        return Json::parse(text.begin(), text.end());
    } catch (Json::exception const& error) {
        throw error_at(path, std::string("invalid JSON: ") + error.what());
    }
}

auto require_object(Json const& value, std::string const& path) -> Json const&
{
    if (!value.is_object()) {
        throw error_at(path, "expected object");
    }
    return value;
}

void require_allowed_keys(Json const& object, std::initializer_list<char const*> allowed,
                          std::string const& path)
{
    require_object(object, path);
    for (auto const& item : object.items()) {
        bool allowed_key = false;
        for (char const* key : allowed) {
            if (item.key() == key) {
                allowed_key = true;
                break;
            }
        }
        if (!allowed_key) {
            throw error_at(path, "unknown field '" + item.key() + "'");
        }
    }
}

auto require_field(Json const& object, char const* key, std::string const& path) -> Json const&
{
    require_object(object, path);
    auto const it = object.find(key);
    if (it == object.end()) {
        throw error_at(path, std::string("missing field '") + key + "'");
    }
    return *it;
}

auto require_uint64(Json const& value, std::string const& path) -> std::uint64_t
{
    if (!value.is_number_integer()) {
        throw error_at(path, "expected integer");
    }
    if (value.is_number_unsigned()) {
        return value.get<std::uint64_t>();
    }
    const auto signed_value = value.get<std::int64_t>();
    if (signed_value < 0) {
        throw error_at(path, "must be non-negative");
    }
    return static_cast<std::uint64_t>(signed_value);
}

auto csv_escape(std::string_view value) -> std::string
{
    std::string out;
    out.reserve(value.size() + 2U);
    out.push_back('"');
    for (char ch : value) {
        if (ch == '"') {
            out.push_back('"');
            out.push_back('"');
        } else {
            out.push_back(ch);
        }
    }
    out.push_back('"');
    return out;
}

auto base64_index(char ch) noexcept -> int
{
    if (ch >= 'A' && ch <= 'Z') {
        return ch - 'A';
    }
    if (ch >= 'a' && ch <= 'z') {
        return ch - 'a' + 26;
    }
    if (ch >= '0' && ch <= '9') {
        return ch - '0' + 52;
    }
    if (ch == '+') {
        return 62;
    }
    if (ch == '/') {
        return 63;
    }
    return -1;
}

}  // namespace

ExperimentRecorder::ExperimentRecorder(ExperimentRecorderConfig config, std::string metadata_json)
    : config_(config)
{
    const Json metadata = parse_json_value(metadata_json, "$.metadata");
    require_object(metadata, "$.metadata");
    metadata_json_ = metadata.dump();
}

auto ExperimentRecorder::record(TimeNs sim_time_ns, std::string kind, std::string payload_json,
                                std::uint64_t session_generation) -> std::uint64_t
{
    if (kind.empty()) {
        throw ExperimentLogError("event kind must not be empty");
    }
    if (sim_time_ns < 0) {
        throw ExperimentLogError("event sim_time_ns must be non-negative");
    }
    const Json payload = parse_json_value(payload_json, "$.payload");
    if (events_.size() >= config_.max_events) {
        ++dropped_events_;
        if (config_.overflow != ExperimentLogOverflow::kDropOldest || events_.empty()) {
            return 0U;
        }
        events_.erase(events_.begin());
    }
    ExperimentEvent event;
    event.sequence = events_.empty() ? 1U : events_.back().sequence + 1U;
    event.sim_time_ns = sim_time_ns;
    event.session_generation = session_generation;
    event.kind = std::move(kind);
    event.payload_json = payload.dump();
    const std::uint64_t sequence = event.sequence;
    events_.push_back(std::move(event));
    return sequence;
}

auto ExperimentRecorder::events() const noexcept -> std::vector<ExperimentEvent> const&
{
    return events_;
}

auto ExperimentRecorder::dropped_events() const noexcept -> std::uint64_t
{
    return dropped_events_;
}

auto ExperimentRecorder::metadata_json() const noexcept -> std::string const&
{
    return metadata_json_;
}

auto ExperimentRecorder::config() const noexcept -> ExperimentRecorderConfig const&
{
    return config_;
}

void ExperimentRecorder::update_metadata(std::string metadata_json, std::uint64_t generation)
{
    const Json metadata = parse_json_value(metadata_json, "$.metadata");
    require_object(metadata, "$.metadata");
    metadata_json_ = metadata.dump();
    if (generation != 0U && !generation_manifests_.contains(generation)) {
        // A generation's initial manifest is registered at session start and
        // remains immutable; mid-generation changes are identity epochs.
        generation_manifests_[generation] = metadata_json_;
    }
}

void ExperimentRecorder::set_generation_manifest(std::uint64_t generation,
                                                 std::string metadata_json)
{
    if (generation == 0U) {
        throw ExperimentLogError("generation manifest requires a non-zero generation");
    }
    const Json metadata = parse_json_value(metadata_json, "$.metadata");
    require_object(metadata, "$.metadata");
    const std::string canonical = metadata.dump();
    if (const auto it = generation_manifests_.find(generation); it != generation_manifests_.end()) {
        if (it->second != canonical) {
            throw ExperimentLogError("generation manifest is immutable and already recorded");
        }
        return;
    }
    generation_manifests_[generation] = canonical;
}

auto ExperimentRecorder::generation_manifests() const noexcept
    -> std::map<std::uint64_t, std::string> const&
{
    return generation_manifests_;
}

auto ExperimentRecorder::update_event_payload(std::uint64_t sequence, std::string payload_json)
    -> bool
{
    const Json payload = parse_json_value(payload_json, "$.payload");
    const std::string canonical = payload.dump();
    for (auto& event : events_) {
        if (event.sequence == sequence) {
            event.payload_json = canonical;
            return true;
        }
    }
    return false;
}

void ExperimentRecorder::set_integrity(std::string integrity_json)
{
    const Json integrity = parse_json_value(integrity_json, "$.integrity");
    require_object(integrity, "$.integrity");
    integrity_json_ = integrity.dump();
}

auto ExperimentRecorder::integrity_json() const noexcept -> std::string const&
{
    return integrity_json_;
}

auto ExperimentRecorder::export_json(int indent) const -> std::string
{
    Json root = Json::object();
    root["schema_version"] = 1;
    root["metadata"] = parse_json_value(metadata_json_, "$.metadata");
    root["dropped_events"] = dropped_events_;
    Json manifests = Json::array();
    for (auto const& [generation, manifest_json] : generation_manifests_) {
        manifests.push_back(Json{{"generation", generation},
                                 {"metadata", parse_json_value(manifest_json, "$.metadata")}});
    }
    root["generation_manifests"] = std::move(manifests);
    if (!integrity_json_.empty()) {
        root["integrity"] = parse_json_value(integrity_json_, "$.integrity");
    }
    Json events = Json::array();
    for (auto const& event : events_) {
        Json item = Json::object();
        item["sequence"] = event.sequence;
        item["sim_time_ns"] = event.sim_time_ns;
        item["session_generation"] = event.session_generation;
        item["kind"] = event.kind;
        item["payload"] = parse_json_value(event.payload_json, "$.events[].payload");
        events.push_back(std::move(item));
    }
    root["events"] = std::move(events);
    if (indent >= 0) {
        return root.dump(indent) + "\n";
    }
    return root.dump();
}

auto ExperimentRecorder::export_csv() const -> std::string
{
    std::string out = "sequence,sim_time_ns,session_generation,kind,payload_json\n";
    for (auto const& event : events_) {
        out += std::to_string(event.sequence);
        out.push_back(',');
        out += std::to_string(event.sim_time_ns);
        out.push_back(',');
        out += std::to_string(event.session_generation);
        out.push_back(',');
        out += csv_escape(event.kind);
        out.push_back(',');
        out += csv_escape(event.payload_json);
        out.push_back('\n');
    }
    return out;
}

void ExperimentRecorder::save_json(std::filesystem::path const& path, int indent) const
{
    std::filesystem::path temp_path = path;
    temp_path += ".tmp";
    {
        std::ofstream output(temp_path, std::ios::binary | std::ios::trunc);
        if (!output) {
            throw ExperimentLogError("failed to open experiment JSON for writing: " +
                                     path.string());
        }
        const std::string text = export_json(indent);
        output.write(text.data(), static_cast<std::streamsize>(text.size()));
        output.flush();
        if (!output) {
            std::error_code ignored;
            std::filesystem::remove(temp_path, ignored);
            throw ExperimentLogError("failed to write experiment JSON: " + path.string());
        }
    }
    std::error_code error;
    if (!replace_file_safely(temp_path, path, error)) {
        std::error_code ignored;
        std::filesystem::remove(temp_path, ignored);
        throw ExperimentLogError("failed to atomically replace experiment JSON: " +
                                 error.message());
    }
}

void ExperimentRecorder::save_csv(std::filesystem::path const& path) const
{
    std::filesystem::path temp_path = path;
    temp_path += ".tmp";
    {
        std::ofstream output(temp_path, std::ios::binary | std::ios::trunc);
        if (!output) {
            throw ExperimentLogError("failed to open experiment CSV for writing: " + path.string());
        }
        const std::string text = export_csv();
        output.write(text.data(), static_cast<std::streamsize>(text.size()));
        output.flush();
        if (!output) {
            std::error_code ignored;
            std::filesystem::remove(temp_path, ignored);
            throw ExperimentLogError("failed to write experiment CSV: " + path.string());
        }
    }
    std::error_code error;
    if (!replace_file_safely(temp_path, path, error)) {
        std::error_code ignored;
        std::filesystem::remove(temp_path, ignored);
        throw ExperimentLogError("failed to atomically replace experiment CSV: " + error.message());
    }
}

auto load_experiment_log_from_json(std::string_view json_text) -> ExperimentLog
{
    const std::string root_path = "$";
    const Json root = parse_json_value(json_text, root_path);
    require_allowed_keys(root,
                         {"schema_version", "metadata", "dropped_events", "events",
                          "generation_manifests", "integrity"},
                         root_path);

    const std::uint64_t schema_version =
        require_uint64(require_field(root, "schema_version", root_path), "$.schema_version");
    if (schema_version != 1U) {
        throw error_at("$.schema_version", "unsupported schema_version (expected 1)");
    }
    const Json& metadata_field = require_field(root, "metadata", root_path);
    const std::string metadata_path = "$.metadata";
    const Json& metadata = require_object(metadata_field, metadata_path);
    const std::uint64_t dropped_events =
        require_uint64(require_field(root, "dropped_events", root_path), "$.dropped_events");
    const Json& events_value = require_field(root, "events", root_path);
    if (!events_value.is_array()) {
        throw error_at("$.events", "expected array");
    }

    ExperimentLog log;
    log.schema_version = 1;
    log.metadata_json = metadata.dump();
    log.dropped_events = dropped_events;
    const auto manifests_it = root.find("generation_manifests");
    if (manifests_it != root.end()) {
        const std::string manifests_path = "$.generation_manifests";
        if (!manifests_it->is_array()) {
            throw error_at(manifests_path, "expected array");
        }
        for (std::size_t i = 0; i < manifests_it->size(); ++i) {
            const std::string path = manifests_path + "[" + std::to_string(i) + "]";
            const Json& item = require_object((*manifests_it)[i], path);
            require_allowed_keys(item, {"generation", "metadata"}, path);
            const std::uint64_t generation =
                require_uint64(require_field(item, "generation", path), path + ".generation");
            const Json manifest =
                require_object(require_field(item, "metadata", path), path + ".metadata");
            if (generation == 0U) {
                throw error_at(path + ".generation", "must be positive");
            }
            if (log.generation_manifests.contains(generation)) {
                throw error_at(path + ".generation", "duplicate generation manifest");
            }
            log.generation_manifests.emplace(generation, manifest.dump());
        }
    }
    if (const auto integrity_it = root.find("integrity"); integrity_it != root.end()) {
        const Json integrity = require_object(*integrity_it, "$.integrity");
        log.integrity_json = integrity.dump();
    }
    log.events.reserve(events_value.size());
    std::uint64_t previous_sequence = 0U;
    for (std::size_t i = 0; i < events_value.size(); ++i) {
        const std::string path = "$.events[" + std::to_string(i) + "]";
        const Json& item = require_object(events_value[i], path);
        require_allowed_keys(
            item, {"sequence", "sim_time_ns", "session_generation", "kind", "payload"}, path);
        ExperimentEvent event;
        event.sequence = require_uint64(require_field(item, "sequence", path), path + ".sequence");
        if (event.sequence <= previous_sequence) {
            throw error_at(path + ".sequence", "must be strictly increasing");
        }
        previous_sequence = event.sequence;
        const std::uint64_t sim_time =
            require_uint64(require_field(item, "sim_time_ns", path), path + ".sim_time_ns");
        if (sim_time > static_cast<std::uint64_t>(std::numeric_limits<TimeNs>::max())) {
            throw error_at(path + ".sim_time_ns", "out of range");
        }
        event.sim_time_ns = static_cast<TimeNs>(sim_time);
        const auto generation_it = item.find("session_generation");
        if (generation_it != item.end()) {
            event.session_generation = require_uint64(*generation_it, path + ".session_generation");
        }
        const Json& kind = require_field(item, "kind", path);
        if (!kind.is_string() || kind.get<std::string>().empty()) {
            throw error_at(path + ".kind", "expected non-empty string");
        }
        event.kind = kind.get<std::string>();
        event.payload_json = require_field(item, "payload", path).dump();
        log.events.push_back(std::move(event));
    }
    return log;
}

auto load_experiment_log_from_file(std::filesystem::path const& path) -> ExperimentLog
{
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        throw ExperimentLogError("failed to open experiment log: " + path.string());
    }
    std::ostringstream buffer;
    buffer << input.rdbuf();
    if (input.bad()) {
        throw ExperimentLogError("failed to read experiment log: " + path.string());
    }
    try {
        return load_experiment_log_from_json(buffer.str());
    } catch (ExperimentLogError const& error) {
        throw ExperimentLogError(path.string() + ": " + error.what());
    }
}

ExperimentReplay::ExperimentReplay(ExperimentLog log) : log_(std::move(log)) {}

auto ExperimentReplay::log() const noexcept -> ExperimentLog const&
{
    return log_;
}

auto ExperimentReplay::remaining() const noexcept -> std::size_t
{
    return log_.events.size() - index_;
}

auto ExperimentReplay::current_index() const noexcept -> std::size_t
{
    return index_;
}

auto ExperimentReplay::next_time_ns() const noexcept -> std::optional<TimeNs>
{
    if (index_ >= log_.events.size()) {
        return std::nullopt;
    }
    return log_.events[index_].sim_time_ns;
}

auto ExperimentReplay::pop_next() -> std::optional<ExperimentEvent>
{
    if (index_ >= log_.events.size()) {
        return std::nullopt;
    }
    ExperimentEvent event = log_.events[index_];
    ++index_;
    return event;
}

auto ExperimentReplay::pop_until(TimeNs target_ns) -> std::vector<ExperimentEvent>
{
    std::vector<ExperimentEvent> out;
    while (index_ < log_.events.size() && log_.events[index_].sim_time_ns <= target_ns) {
        out.push_back(log_.events[index_]);
        ++index_;
    }
    return out;
}

void ExperimentReplay::reset() noexcept
{
    index_ = 0;
}

auto ExperimentReplay::for_generation(std::uint64_t generation) const -> ExperimentReplay
{
    ExperimentLog filtered;
    filtered.schema_version = log_.schema_version;
    filtered.metadata_json = log_.metadata_json;
    if (const auto it = log_.generation_manifests.find(generation);
        it != log_.generation_manifests.end()) {
        filtered.metadata_json = it->second;
    }
    filtered.dropped_events = log_.dropped_events;
    filtered.generation_manifests = log_.generation_manifests;
    filtered.integrity_json = log_.integrity_json;
    for (auto const& event : log_.events) {
        if (event.session_generation == generation) {
            filtered.events.push_back(event);
        }
    }
    return ExperimentReplay(std::move(filtered));
}

auto base64_encode(std::span<const std::uint8_t> bytes) -> std::string
{
    static constexpr char kTable[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((bytes.size() + 2U) / 3U) * 4U);
    std::size_t i = 0;
    while (i + 3U <= bytes.size()) {
        const std::uint32_t value = (static_cast<std::uint32_t>(bytes[i]) << 16U) |
                                    (static_cast<std::uint32_t>(bytes[i + 1U]) << 8U) |
                                    static_cast<std::uint32_t>(bytes[i + 2U]);
        out.push_back(kTable[(value >> 18U) & 0x3FU]);
        out.push_back(kTable[(value >> 12U) & 0x3FU]);
        out.push_back(kTable[(value >> 6U) & 0x3FU]);
        out.push_back(kTable[value & 0x3FU]);
        i += 3U;
    }
    const std::size_t remaining = bytes.size() - i;
    if (remaining == 1U) {
        const std::uint32_t value = static_cast<std::uint32_t>(bytes[i]) << 16U;
        out.push_back(kTable[(value >> 18U) & 0x3FU]);
        out.push_back(kTable[(value >> 12U) & 0x3FU]);
        out.push_back('=');
        out.push_back('=');
    } else if (remaining == 2U) {
        const std::uint32_t value = (static_cast<std::uint32_t>(bytes[i]) << 16U) |
                                    (static_cast<std::uint32_t>(bytes[i + 1U]) << 8U);
        out.push_back(kTable[(value >> 18U) & 0x3FU]);
        out.push_back(kTable[(value >> 12U) & 0x3FU]);
        out.push_back(kTable[(value >> 6U) & 0x3FU]);
        out.push_back('=');
    }
    return out;
}

auto base64_decode(std::string_view text) -> std::vector<std::uint8_t>
{
    if (text.size() % 4U != 0U) {
        throw ExperimentLogError("invalid base64 length");
    }
    std::vector<std::uint8_t> out;
    out.reserve((text.size() / 4U) * 3U);
    for (std::size_t i = 0; i < text.size(); i += 4U) {
        const char c0 = text[i];
        const char c1 = text[i + 1U];
        const char c2 = text[i + 2U];
        const char c3 = text[i + 3U];
        const int v0 = base64_index(c0);
        const int v1 = base64_index(c1);
        if (v0 < 0 || v1 < 0) {
            throw ExperimentLogError("invalid base64 character");
        }
        const bool pad2 = c2 == '=';
        const bool pad3 = c3 == '=';
        if (pad2 && !pad3) {
            throw ExperimentLogError("invalid base64 padding");
        }
        const int v2 = pad2 ? 0 : base64_index(c2);
        const int v3 = pad3 ? 0 : base64_index(c3);
        if (v2 < 0 || v3 < 0) {
            throw ExperimentLogError("invalid base64 character");
        }
        const std::uint32_t value =
            (static_cast<std::uint32_t>(v0) << 18U) | (static_cast<std::uint32_t>(v1) << 12U) |
            (static_cast<std::uint32_t>(v2) << 6U) | static_cast<std::uint32_t>(v3);
        out.push_back(static_cast<std::uint8_t>((value >> 16U) & 0xFFU));
        if (!pad2) {
            out.push_back(static_cast<std::uint8_t>((value >> 8U) & 0xFFU));
        }
        if (!pad3) {
            out.push_back(static_cast<std::uint8_t>(value & 0xFFU));
        }
        if ((pad2 || pad3) && i + 4U != text.size()) {
            throw ExperimentLogError("invalid base64 padding position");
        }
    }
    return out;
}

}  // namespace fogrescue::core
