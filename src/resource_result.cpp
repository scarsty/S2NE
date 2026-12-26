#include "resource_result.h"
#include "path_encoding.h"
#include "text_encoding.h"
#include <limits>
#include <mutex>
#include <unordered_map>

namespace s2ne
{
auto content_installation_root(const std::filesystem::path& root) -> std::filesystem::path
{
    const auto path = std::filesystem::absolute(root).lexically_normal();
    const auto name = path.filename();
    if (name == "ne" || name == "dr" || name == "s1") { return path.parent_path(); }
    return path;
}

auto default_content_root(const std::filesystem::path& root) -> std::filesystem::path
{
    const auto installation = content_installation_root(root);
    const auto ne = installation / "ne";
    return std::filesystem::is_regular_file(ne / "SUPERSP.PAL") ? ne : installation;
}

auto resolve_content_file(const std::filesystem::path& root, const std::filesystem::path& relative) -> std::filesystem::path
{
    const auto local = root / relative;
    if (std::filesystem::exists(local)) { return local; }
    const auto installation = content_installation_root(root);
    for (const auto& base : { default_content_root(root), installation })
    {
        const auto candidate = base / relative;
        if (std::filesystem::exists(candidate)) { return candidate; }
    }
    return local;
}

auto stage_content_file(const std::filesystem::path& root, const std::filesystem::path& relative) -> std::filesystem::path
{
    const auto canonical = root / "stage" / relative;
    if (std::filesystem::exists(canonical)) { return canonical; }
    for (const auto* legacy : { "stages", "json" })
    {
        const auto candidate = root / legacy / relative;
        if (std::filesystem::exists(candidate)) { return candidate; }
    }
    return canonical;
}

auto read_resource(const std::filesystem::path& path) -> Result<std::vector<uint8_t>>
{
    StartupTrace trace("Resource");
    const auto resolved = path;
    auto ext = path_utf8(resolved.extension());
    for (char& ch : ext)
    {
        if (ch >= 'A' && ch <= 'Z') { ch = char(ch - 'A' + 'a'); }
    }
    const bool cacheable = ext == ".bin" || ext == ".cel" || ext == ".dat" || ext == ".pal" || ext == ".prg";
    auto load = [&]() -> Result<std::vector<uint8_t>>
    {
        if (resolved.filename() == "SUPERSP.PRG")
        {
            return ResourceBundle(resolved.parent_path()).try_prg_image();
        }
        std::ifstream file(resolved, std::ios::binary | std::ios::ate);
        if (!file)
        {
            return Result<std::vector<uint8_t>>::failure(make_error("Cannot open resource: " + path_utf8(path)));
        }
        const auto length = file.tellg();
        if (length < 0 || uint64_t(length) > std::vector<uint8_t>().max_size())
        {
            return Result<std::vector<uint8_t>>::failure(make_error("Invalid resource length: " + path_utf8(path)));
        }
        std::vector<uint8_t> bytes(size_t(length), uint8_t{});
        file.seekg(0);
        if (!file.read(reinterpret_cast<char*>(bytes.data()), std::streamsize(bytes.size())))
        {
            return Result<std::vector<uint8_t>>::failure(make_error("Cannot read resource: " + path_utf8(path)));
        }
        trace.mark(path_utf8(resolved.filename()) + " bytes=" + std::to_string(bytes.size()));
        return Result<std::vector<uint8_t>>::success(std::move(bytes));
    };
    if (!cacheable) { return load(); }
    auto cached = load_shared_resource(resolved, "read_resource", load);
    if (!cached) { return Result<std::vector<uint8_t>>::failure(cached.error()); }
    const auto& vec = static_cast<const std::vector<uint8_t>&>(cached.value());
    return Result<std::vector<uint8_t>>::success(vec);
}

namespace
{
using Json = FakeJson;
using Bytes = std::vector<uint8_t>;

struct InvalidStageField
{
};

auto stage_number(const Json& value, unsigned maximum, int minimum = 0) -> unsigned
{
    if (!value.is_number_integer() || value < minimum || value > maximum) { throw InvalidStageField{}; }
    return unsigned(value.get<int>());
}

auto stage_array(const Json& value, size_t maximum) -> const Json&
{
    if (!value.is_array() || value.size() > maximum) { throw InvalidStageField{}; }
    return value;
}

auto stage_bytes(const Json& value, size_t count) -> Bytes
{
    if (stage_array(value, count).size() != count) { throw InvalidStageField{}; }
    Bytes bytes;
    for (const auto& item : value) { bytes.push_back(uint8_t(stage_number(item, 255))); }
    return bytes;
}

auto stage_text(const Json& value, size_t maximum) -> Bytes
{
    Bytes bytes;
    if (!read_json_text(value, bytes) || bytes.size() > maximum)
    {
        throw InvalidStageField{};
    }
    return bytes;
}

void stage_put(Bytes& bytes, size_t at, unsigned value, size_t width = 2)
{
    for (size_t i = 0; i < width; ++i) { bytes.at(at + i) = uint8_t(value >> (i * 8)); }
}

void stage_word(Bytes& bytes, unsigned value)
{
    bytes.push_back(uint8_t(value));
    bytes.push_back(uint8_t(value >> 8));
}

void stage_append(Bytes& bytes, const Bytes& content) { bytes.insert(bytes.end(), content.begin(), content.end()); }

void stage_words(Bytes& bytes, const Json& values)
{
    for (const auto& value : values) { stage_word(bytes, stage_number(value, 32767, -32768)); }
}

void stage_script(Bytes& data, const Json& events)
{
    Bytes script(4 + stage_array(events, 65535 / 20).size() * 20);
    stage_put(script, 0, unsigned(events.size()));
    size_t at = 4;
    for (const auto& event : events)
    {
        script[at] = uint8_t(stage_number(event.at("type"), 255));
        stage_put(script, at + 1, stage_number(event.at("condition"), 65535));
        const auto& operands = stage_array(event.at("operands"), 4);
        if (operands.size() != 4) { throw InvalidStageField{}; }
        for (size_t i = 0; i < 4; ++i) { stage_put(script, at + 3 + i * 2, stage_number(operands[i], 65535)); }
        script[at + 11] = uint8_t(stage_number(event.at("completion_flag"), 80));
        stage_put(script, at + 12, unsigned(script.size()), 4);
        stage_put(script, at + 16, stage_number(event.at("reserved"), 65535));
        const auto& lines = stage_array(event.at("lines"), 65535 / 23);
        stage_put(script, at + 18, unsigned(lines.size()));
        Bytes directory(lines.size() * 23), strings;
        size_t p = 0;
        for (const auto& line : lines)
        {
            stage_put(directory, p, stage_number(line.at("speaker"), 32767, -32768));
            stage_put(directory, p + 2, stage_number(line.at("music_before"), 32767, -32768));
            stage_put(directory, p + 4, stage_number(line.at("music_after"), 32767, -32768));
            const auto name = stage_text(line.at("name"), 13);
            std::copy(name.begin(), name.end(), directory.begin() + p + 6);
            const auto text = stage_text(line.at("text"), 65534);
            if (strings.size() + text.size() + 1 > 65535) { throw InvalidStageField{}; }
            stage_put(directory, p + 19, unsigned(strings.size()));
            stage_put(directory, p + 21, unsigned(text.size() + 1));
            stage_append(strings, text);
            strings.push_back(0);
            p += 23;
        }
        if (script.size() + directory.size() + strings.size() - 4 > 65535) { throw InvalidStageField{}; }
        stage_append(script, directory);
        stage_append(script, strings);
        at += 20;
    }
    stage_put(script, 2, unsigned(script.size() - 4));
    stage_append(data, script);
}

void apply_stage_json(Bytes& bin, size_t table, unsigned id, const Json& stage, bool s1)
{
    if (stage_number(stage.at("id"), 255) != id) { throw InvalidStageField{}; }
    const auto& header = stage.at("header");
    const auto& units = stage_array(stage.at("units"), 255);
    const auto& sections = stage_array(stage.at("sections"), 255);
    Bytes record(30), data;
    record[8] = uint8_t(units.size());
    for (const auto& [at, key] : { std::pair{ 9, "map" }, { 10, "music" }, { 12, "next_stage" }, { 16, "alternate_stage" }, { 21, "mode" } })
    {
        record[at] = uint8_t(stage_number(header.at(key), 255));
    }
    const auto flags = stage_bytes(header.at("flags"), 3);
    std::copy(flags.begin(), flags.end(), record.begin() + 18);
    const auto reserved = stage_bytes(header.at("reserved"), 8);
    size_t i = 0;
    for (size_t at : { 11, 13, 14, 15, 17, 22, 23, 24 }) { record[at] = reserved[i++]; }
    record[25] = uint8_t(sections.size());
    for (const auto& section : sections)
    {
        const auto kind = stage_number(section.at("type"), 65535);
        const auto count = stage_array(section.at("values"), 65535).size();
        if (kind == 5 && (count % 4 || count > 80)) { throw InvalidStageField{}; }
        stage_word(data, kind);
        stage_word(data, unsigned(count));
    }
    for (const auto& section : sections) { stage_words(data, section.at("values")); }
    stage_put(record, 26, unsigned(data.size()), 4);
    for (const auto& unit : units)
    {
        auto bytes = stage_bytes(unit.at("record"), 101);
        const auto& inventory = stage_array(unit.at(s1 ? "s1_drops" : "inventory"), 4);
        if (inventory.size() != 4) { throw InvalidStageField{}; }
        for (size_t slot = 0; slot < inventory.size(); ++slot)
        {
            stage_put(bytes, 55 + slot * 2, stage_number(inventory[slot], 65535));
        }
        stage_append(data, bytes);
    }
    const auto name = stage_text(stage.at("name"), 65535), briefing = stage_text(stage.at("briefing"), 65535);
    const auto victory = stage_text(stage.at("victory"), 65535), defeat = stage_text(stage.at("defeat"), 65535);
    const auto& wins = stage_array(stage.at("victory_conditions"), 2);
    if (wins.size() != 2) { throw InvalidStageField{}; }
    const auto& win1 = stage_array(wins[0], 65535);
    const auto& win2 = stage_array(wins[1], 65535);
    const auto& losses = stage_array(stage.at("defeat_conditions"), 65535);
    for (auto count : { name.size(), briefing.size(), victory.size(), defeat.size(), win1.size(), win2.size(), losses.size() })
    {
        stage_word(data, unsigned(count));
    }
    stage_append(data, name);
    stage_append(data, briefing);
    stage_append(data, victory);
    stage_words(data, win1);
    stage_words(data, win2);
    stage_append(data, defeat);
    stage_words(data, losses);
    stage_script(data, stage.at("events"));
    if (bin.size() - table > (std::numeric_limits<uint32_t>::max)() - data.size()) { throw InvalidStageField{}; }
    stage_put(record, 0, unsigned(bin.size() - table), 4);
    stage_put(record, 4, unsigned(data.size()), 4);
    std::copy(record.begin(), record.end(), bin.begin() + table + 2 + (id - 1) * 30);
    stage_append(bin, data);
}

auto read_stage_resource(const std::filesystem::path& path) -> Result<Bytes>
{
    auto binary = read_resource(path);
    if (!binary) { return binary; }
    const auto root = path.parent_path();
    auto manifest_result = read_content_manifest(root);
    if (!manifest_result) { return Result<Bytes>::failure(manifest_result.error()); }
    if (!manifest_result.value()) { return binary; }
    const auto& content = *manifest_result.value();
    const auto manifest = root / "content.json";
    const auto pack = content_pack(content);
    if (pack == ContentPack::ne) { return binary; }
    auto palette = read_shared_resource(root / "SUPERSP.PAL");
    if (!palette) { return Result<Bytes>::failure(palette.error()); }
    ResourceReader pal(palette.value()), reader(binary.value());
    const size_t table = pal.pal_bin_offset(1, "Invalid converted stage table address");
    if (!pal) { return Result<Bytes>::failure(pal.error()); }
    const auto count = reader.number(table);
    if (!reader.extent(table + 2, size_t(count) * 30) || !reader) { return Result<Bytes>::failure(reader.error()); }
    auto source = manifest;
    try
    {
        const auto& stages = stage_array(content.at("available_stages"), std::min(count, 255u));
        if (stages.empty()) { throw InvalidStageField{}; }
        unsigned previous = 0;
        for (const auto& value : stages)
        {
            const auto id = stage_number(value, std::min(count, 255u), 1);
            if (id <= previous) { throw InvalidStageField{}; }
            previous = id;
            source = stage_content_file(root, "stage-" + std::to_string(id) + ".json");
            std::ifstream input(source, std::ios::binary);
            if (!input) { return Result<Bytes>::failure(make_error("Cannot open converted stage JSON: " + path_utf8(source))); }
            apply_stage_json(binary.value(), table, id, Json::parse(input), pack == ContentPack::s1);
            source = manifest;
        }
    } catch (const Json::exception& error)
    {
        return Result<Bytes>::failure(make_error("Invalid converted stage JSON: " + path_utf8(source) + ": " + error.what()));
    } catch (const InvalidStageField&)
    {
        return Result<Bytes>::failure(make_error("Invalid converted stage JSON fields: " + path_utf8(source)));
    }
    return binary;
}
}    //namespace

auto read_shared_resource(const std::filesystem::path& path, ResourceDomain domain) -> Result<SharedBytes>
{
    const auto resolved = path;
    const bool prg = resolved.filename() == "SUPERSP.PRG";
    const auto identity = prg ? "domain=" + std::to_string(unsigned(domain)) + ";palette=" + path_utf8(std::filesystem::weakly_canonical(resolved.parent_path() / "SUPERSP.PAL")) : "";
    return load_shared_resource(resolved, identity, [&]() -> Result<std::vector<uint8_t>>
        {
            if (prg) { return ResourceBundle(resolved.parent_path()).try_prg_image(domain); }
            if (resolved.filename() == "SUPERSP.BIN") { return read_stage_resource(resolved); }
            return read_resource(resolved);
        });
}

ResourceReader::ResourceReader(std::span<const uint8_t> bytes) : bytes_(bytes) {}

auto ResourceReader::extent(size_t position, size_t count) -> bool
{
    if (position > bytes_.size() || count > bytes_.size() - position)
    {
        reject("Truncated resource field");
        return false;
    }
    return true;
}

auto ResourceReader::number(size_t position, unsigned count) -> unsigned
{
    if (!extent(position, count))
    {
        return 0;
    }
    unsigned value = 0;
    for (unsigned i = 0; i < count; ++i)
    {
        value |= unsigned(bytes_[position + i]) << (8 * i);
    }
    return value;
}

auto ResourceReader::pal_bin_offset(unsigned id, const char* message) -> size_t
{
    const unsigned raw = number(848 + (id - 1) * 8, 4), base = 11 + (id - 1);
    if (!*this || raw < base)
    {
        reject(message);
        return 0;
    }
    return size_t(raw - base);
}

auto ResourceReader::pal_cel_offset(unsigned id, const char* message) -> size_t
{
    const unsigned raw = number(808 + 8 * (64 + id - 1), 4), base = 10 + (id - 1);
    if (!*this || raw < base)
    {
        reject(message);
        return 0;
    }
    return size_t(raw - base);
}

auto ResourceReader::reject(std::string message) -> void
{
    if (!error_)
    {
        error_ = make_error(std::move(message));
    }
}

ResourceReader::operator bool() const { return !error_; }

auto ResourceReader::error() const -> const Error& { return *error_; }

auto read_combat_resources(const std::filesystem::path& root) -> Result<CombatResources>
{
    auto bin = read_shared_resource(root / "SUPERSP.BIN"), pal = read_shared_resource(root / "SUPERSP.PAL");
    if (!bin)
    {
        return Result<CombatResources>::failure(bin.error());
    }
    if (!pal)
    {
        return Result<CombatResources>::failure(pal.error());
    }
    CombatResources result{ std::move(bin).value(), std::move(pal).value(), 0 };
    ResourceReader p(result.pal), b(result.bin);
    size_t c = p.pal_bin_offset(10, "Invalid combat configuration address");
    if (!p)
    {
        return Result<CombatResources>::failure(p.error());
    }
    c += 2 + 4 * size_t(b.number(c));
    c += 2 + b.number(c);
    c += 2;
    if (!b.extent(c, 256) || !b)
    {
        return Result<CombatResources>::failure(b.error());
    }
    result.config = c;
    for (size_t i = 0; i < result.config_values.size(); ++i)
    {
        result.config_values[i] = int(int8_t(result.bin[c + i]));
    }
    return Result<CombatResources>::success(std::move(result));
}

auto read_content_manifest(const std::filesystem::path& root) -> Result<std::optional<FakeJson>>
{
    const auto manifest = root / "content.json";
    std::error_code ec;
    if (!std::filesystem::is_regular_file(manifest, ec))
    {
        return Result<std::optional<FakeJson>>::success(std::nullopt);
    }
    const auto mtime = std::filesystem::last_write_time(manifest, ec);
    const auto canonical = std::filesystem::weakly_canonical(manifest, ec);
    const auto key = path_utf8(ec ? manifest : canonical);
    struct CachedManifest
    {
        std::filesystem::file_time_type mtime{};
        FakeJson json;
    };
    static std::mutex mutex;
    static std::unordered_map<std::string, CachedManifest> cache;
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (const auto it = cache.find(key); it != cache.end() && it->second.mtime == mtime)
        {
            return Result<std::optional<FakeJson>>::success(it->second.json);
        }
    }
    std::ifstream input(manifest, std::ios::binary);
    if (!input)
    {
        return Result<std::optional<FakeJson>>::failure(make_error("Cannot open content manifest: " + path_utf8(manifest)));
    }
    auto content = FakeJson::parse(input, nullptr, false);
    if (!content.is_object() || (content.contains("name") && !content["name"].is_string()))
    {
        return Result<std::optional<FakeJson>>::failure(make_error("Invalid content manifest: " + path_utf8(manifest)));
    }
    {
        std::lock_guard<std::mutex> lock(mutex);
        cache[key] = CachedManifest{ mtime, content };
    }
    return Result<std::optional<FakeJson>>::success(std::move(content));
}

auto content_pack(const FakeJson& manifest) -> ContentPack
{
    const auto name = manifest.value("name", std::string{});
    if (name == "DR") { return ContentPack::dr; }
    if (name == "S1") { return ContentPack::s1; }
    return ContentPack::ne;
}

auto content_pack(const std::filesystem::path& root) -> ContentPack
{
    auto manifest = read_content_manifest(root);
    return (manifest && manifest.value()) ? content_pack(*manifest.value()) : ContentPack::ne;
}

auto is_s1_content(const std::filesystem::path& root) -> bool
{
    return content_pack(root) == ContentPack::s1;
}

auto pcx_palette(std::span<const uint8_t> bytes, const char* context) -> Result<std::span<const uint8_t>>
{
    if (bytes.size() < 769 || bytes[bytes.size() - 769] != 12)
    {
        return Result<std::span<const uint8_t>>::failure(make_error(std::string("Missing ") + context + " PCX palette"));
    }
    return Result<std::span<const uint8_t>>::success(bytes.subspan(bytes.size() - 768, 768));
}

auto decode_pcx_8bit(std::span<const uint8_t> bytes, const char* context) -> Result<DecodedPcx>
{
    if (bytes.size() < 897 || bytes[0] != 10 || bytes[2] != 1 || bytes[3] != 8 || bytes[65] != 1 || bytes[bytes.size() - 769] != 12)
    {
        return Result<DecodedPcx>::failure(make_error(std::string("Invalid ") + context + " PCX"));
    }
    DecodedPcx result;
    result.width = (unsigned(bytes[8]) | (unsigned(bytes[9]) << 8)) + 1;
    result.height = (unsigned(bytes[10]) | (unsigned(bytes[11]) << 8)) + 1;
    const unsigned stride = unsigned(bytes[66]) | (unsigned(bytes[67]) << 8);
    if (!result.width || !result.height || result.width > 8192 || result.height > 8192 || stride < result.width)
    {
        return Result<DecodedPcx>::failure(make_error(std::string("Invalid ") + context + " PCX dimensions"));
    }
    result.palette.assign(bytes.end() - 768, bytes.end());
    result.pixels.resize(size_t(result.width) * result.height);
    const size_t limit = bytes.size() - 769;
    size_t p = 128, pixel = 0, total = size_t(stride) * result.height;
    while (pixel < total)
    {
        if (p >= limit) { return Result<DecodedPcx>::failure(make_error(std::string("Truncated ") + context + " PCX")); }
        unsigned ink = bytes[p++], count = 1;
        if ((ink & 192) == 192)
        {
            count = ink & 63;
            if (p >= limit) { return Result<DecodedPcx>::failure(make_error(std::string("Truncated ") + context + " PCX run")); }
            ink = bytes[p++];
        }
        if (!count || count > total - pixel)
        {
            return Result<DecodedPcx>::failure(make_error(std::string("Invalid ") + context + " PCX run"));
        }
        while (count--)
        {
            if (pixel % stride < result.width)
            {
                result.pixels[(pixel / stride) * result.width + pixel % stride] = uint8_t(ink);
            }
            ++pixel;
        }
    }
    return Result<DecodedPcx>::success(std::move(result));
}
}    //namespace s2ne
