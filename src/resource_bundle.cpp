#include "resource_bundle.h"
#include "path_encoding.h"

namespace s2ne
{
auto SharedBytes::view() const -> const std::vector<uint8_t>&
{
    static const std::vector<uint8_t> empty;
    return bytes_ ? *bytes_ : empty;
}

SharedBytes::SharedBytes(std::vector<uint8_t> bytes) : bytes_(std::make_shared<std::vector<uint8_t>>(std::move(bytes))) {}

SharedBytes::SharedBytes(std::shared_ptr<std::vector<uint8_t>> bytes) : bytes_(std::move(bytes)) {}

auto SharedBytes::size() const -> size_t { return bytes_ ? bytes_->size() : 0; }

auto SharedBytes::empty() const -> bool { return size() == 0; }

auto SharedBytes::data() const -> const uint8_t* { return bytes_ ? bytes_->data() : nullptr; }

auto SharedBytes::mutable_data() -> uint8_t*
{
    detach();
    return bytes_->data();
}

auto SharedBytes::at(size_t index) const -> const uint8_t& { return bytes_->at(index); }

auto SharedBytes::mutable_at(size_t index) -> uint8_t&
{
    detach();
    return bytes_->at(index);
}

auto SharedBytes::operator[](size_t index) const -> const uint8_t& { return bytes_->at(index); }

auto SharedBytes::begin() const -> std::vector<uint8_t>::const_iterator { return view().cbegin(); }

auto SharedBytes::end() const -> std::vector<uint8_t>::const_iterator { return view().cend(); }

auto SharedBytes::assign(std::vector<uint8_t>::const_iterator first, std::vector<uint8_t>::const_iterator last) -> void
{
    detach();
    bytes_->assign(first, last);
}

SharedBytes::operator std::span<const uint8_t>() const { return std::span<const uint8_t>(data(), size()); }

SharedBytes::operator const std::vector<uint8_t>&() const { return view(); }

auto SharedBytes::detach() -> void
{
    if (!bytes_) { bytes_ = std::make_shared<std::vector<uint8_t>>(); }
    else if (bytes_.use_count() != 1) { bytes_ = std::make_shared<std::vector<uint8_t>>(*bytes_); }
}

auto load_shared_resource(const std::filesystem::path& path, const std::string& discriminator, const std::function<Result<std::vector<uint8_t>>()>& loader) -> Result<SharedBytes>
{
    static std::mutex mutex;
    static std::unordered_map<std::string, SharedBytes> cache;
    const auto key = path_utf8(std::filesystem::weakly_canonical(path)) + "#" + discriminator;
    std::lock_guard lock(mutex);
    if (auto found = cache.find(key); found != cache.end())
    {
        return Result<SharedBytes>::success(found->second);
    }
    auto loaded = loader();
    if (!loaded) { return Result<SharedBytes>::failure(loaded.error()); }
    SharedBytes stored(std::move(loaded).value());
    cache[key] = stored;
    return Result<SharedBytes>::success(std::move(stored));
}

auto share_resource(const std::filesystem::path& path, std::vector<uint8_t> bytes, std::string discriminator) -> SharedBytes
{
    return load_shared_resource(path, discriminator, [&]
        {
            return Result<std::vector<uint8_t>>::success(std::move(bytes));
        })
        .value();
}

auto resource_hash(std::span<const uint8_t> bytes) -> uint64_t
{
    uint64_t hash = 14695981039346656037ull;
    for (auto byte : bytes)
    {
        hash = (hash ^ byte) * 1099511628211ull;
    }
    return hash;
}

auto read_bundle(const std::filesystem::path& root, unsigned kind, ResourceDomain domain, unsigned id) -> Result<std::vector<uint8_t>>
{
    StartupTrace trace("Resource");
    auto fail = [](const char* message)
    {
        return Result<std::vector<uint8_t>>::failure(make_error(message));
    };
    if (unsigned(domain) > 1 || (kind != 1 && kind != 2))
    {
        return fail("Invalid logical resource domain/type");
    }
    std::ifstream stream(root / (kind == 1 ? "SUPERSP.DAT" : "SUPERSP.PRG"), std::ios::binary);
    if (!stream)
    {
        return fail("Missing merged resource bundle");
    }
    std::array<uint8_t, 40> header{};
    if (!stream.read(reinterpret_cast<char*>(header.data()), header.size()))
    {
        return fail("Truncated resource bundle header");
    }
    auto number = [](std::span<const uint8_t> bytes, size_t at, unsigned count = 4)
    {
        uint64_t value = 0;
        for (unsigned n = 0; n < count; ++n)
        {
            value |= uint64_t(bytes[at + n]) << (n * 8);
        }
        return value;
    };
    if (!std::equal(header.begin(), header.begin() + 8, "S2NEPK03") || number(header, 8) != 3 || number(header, 12) != kind || number(header, 20) != 2)
    {
        return fail("Invalid merged resource magic/version/type");
    }
    const uint64_t palSize = number(header, 16);
    const uint64_t mappingCount = number(header, 24);
    const uint64_t extentCount = number(header, 28);
    const uint64_t payload = number(header, 32, 8);
    const uint64_t base = 40 + palSize + 64 + (mappingCount + extentCount) * 32;
    stream.seekg(0, std::ios::end);
    const auto length = stream.tellg();
    if (length < 0 || base > uint64_t(length) || payload > uint64_t(length) - base)
    {
        return fail("Merged resource payload length mismatch");
    }
    stream.seekg(std::streamoff(40 + palSize));
    std::array<uint64_t, 2> starts{}, sizes{}, counts{};
    for (unsigned d = 0; d < 2; ++d)
    {
        std::array<uint8_t, 32> descriptor{};
        if (!stream.read(reinterpret_cast<char*>(descriptor.data()), 32))
        {
            return fail("Truncated source descriptor");
        }
        starts[d] = number(descriptor, 8, 8);
        sizes[d] = number(descriptor, 16, 8);
        counts[d] = number(descriptor, 4);
        if (starts[d] > extentCount || counts[d] > extentCount - starts[d] || sizes[d] > 1024ull * 1024 * 1024)
        {
            return fail("Invalid source descriptor");
        }
    }
    uint64_t selectedOffset = 0, selectedSize = 0;
    bool found = id == 0;
    for (uint64_t m = 0; m < mappingCount; ++m)
    {
        std::array<uint8_t, 32> record{};
        if (!stream.read(reinterpret_cast<char*>(record.data()), 32))
        {
            return fail("Truncated merged resource index");
        }
        if (number(record, 0) == unsigned(domain) && number(record, 4) == id)
        {
            selectedOffset = number(record, 8, 8);
            selectedSize = number(record, 16, 8);
            if (selectedOffset > sizes[unsigned(domain)] || selectedSize > sizes[unsigned(domain)] - selectedOffset)
            {
                return fail("Merged resource entry out of range");
            }
            found = true;
        }
    }
    if (!found)
    {
        return fail(("Missing resource ID: kind=" + std::to_string(kind) + " domain=" + std::to_string(unsigned(domain)) + " id=" + std::to_string(id)).c_str());
    }
    struct Extent
    {
        uint64_t logical, size, physical;
    };
    std::vector<Extent> extents;
    extents.reserve(size_t(extentCount));
    for (uint64_t i = 0; i < extentCount; ++i)
    {
        std::array<uint8_t, 32> record{};
        if (!stream.read(reinterpret_cast<char*>(record.data()), record.size()))
        {
            return fail("Truncated shared resource extent");
        }
        Extent extent{ number(record, 0, 8), number(record, 8, 8), number(record, 16, 8) };
        if (extent.physical > payload || extent.size > payload - extent.physical)
        {
            return fail("Invalid shared resource extent");
        }
        extents.push_back(extent);
    }
    const unsigned d = unsigned(domain);
    if (id != 0)
    {
        std::vector<uint8_t> bytes(size_t(selectedSize), uint8_t{});
        for (uint64_t i = starts[d]; i < starts[d] + counts[d]; ++i)
        {
            const auto& extent = extents[size_t(i)];
            const auto begin = std::max(selectedOffset, extent.logical);
            const auto end = std::min(selectedOffset + selectedSize, extent.logical + extent.size);
            if (begin >= end)
            {
                continue;
            }
            stream.seekg(std::streamoff(base + extent.physical + begin - extent.logical));
            if (!stream.read(reinterpret_cast<char*>(bytes.data() + size_t(begin - selectedOffset)), std::streamsize(end - begin)))
            {
                return fail("Truncated shared entry bytes");
            }
        }
        trace.mark("bundle kind=" + std::to_string(kind) + " domain=" + std::to_string(d) + " id=" + std::to_string(id) + " bytes=" + std::to_string(bytes.size()));
        return Result<std::vector<uint8_t>>::success(std::move(bytes));
    }
    std::vector<uint8_t> source(size_t(sizes[d]), uint8_t{});
    for (uint64_t i = starts[d]; i < starts[d] + counts[d]; ++i)
    {
        const auto& extent = extents[size_t(i)];
        if (extent.logical > sizes[d] || extent.size > sizes[d] - extent.logical)
        {
            return fail("Shared resource extent exceeds logical image");
        }
        auto bytes = std::span<uint8_t>(source).subspan(size_t(extent.logical), size_t(extent.size));
        stream.seekg(std::streamoff(base + extent.physical));
        if (!stream.read(reinterpret_cast<char*>(bytes.data()), std::streamsize(bytes.size())))
        {
            return fail("Truncated shared resource block");
        }
    }
    trace.mark("bundle kind=" + std::to_string(kind) + " domain=" + std::to_string(d) + " image bytes=" + std::to_string(source.size()));
    return Result<std::vector<uint8_t>>::success(std::move(source));
}

ResourceBundle::ResourceBundle(const std::filesystem::path& root) : root_(root) {}

auto ResourceBundle::try_dr_entry(unsigned group, unsigned id) const -> Result<std::vector<uint8_t>>
{
    if (group > 2 || !id)
    {
        return Result<std::vector<uint8_t>>::failure(make_error("Invalid DOS resource group/ID"));
    }
    {
        std::ifstream palette(root_ / "SUPER2.PAL", std::ios::binary);
        if (!palette) { return Result<std::vector<uint8_t>>::failure(make_error("Cannot read DOS PAL directory")); }
        std::vector<uint8_t> bytes{ std::istreambuf_iterator<char>(palette), {} };
        auto number = [&](size_t at, unsigned count)
        {
            unsigned value = 0;
            for (unsigned i = 0; i < count; ++i) { value |= unsigned(bytes.at(at + i)) << (8 * i); }
            return value;
        };
        if (bytes.size() < 774 || number(768, 2) < 56 || number(770, 2) < 11 || number(772, 2) < 8)
        {
            return Result<std::vector<uint8_t>>::failure(make_error("Invalid DOS PAL directory"));
        }
        constexpr std::array<unsigned, 3> biases{ 56, 11, 8 };
        const unsigned count = number(768 + group * 2, 2) - biases[group];
        size_t table = 774;
        for (unsigned i = 0; i < group; ++i) { table += size_t(number(768 + i * 2, 2) - biases[i]) * 8; }
        if (id > count || table > bytes.size() || size_t(count) * 8 > bytes.size() - table)
        {
            return Result<std::vector<uint8_t>>::failure(make_error("Invalid DOS resource ID/directory"));
        }
        const unsigned bias = biases[group] + id - 1;
        const size_t record = table + (id - 1) * 8;
        const unsigned rawOffset = number(record, 4), rawLength = number(record + 4, 4);
        constexpr std::array<const char*, 3> filenames{ "SUPER2.CEL", "SUPER2.BIN", "SUPER2.DAT" };
        std::ifstream data(root_ / filenames[group], std::ios::binary | std::ios::ate);
        const auto length = data.tellg();
        if (!data || length < 0 || rawOffset < bias || rawLength < bias || uint64_t(rawOffset - bias) + rawLength - bias > uint64_t(length))
        {
            return Result<std::vector<uint8_t>>::failure(make_error("Invalid DOS resource extent"));
        }
        std::vector<uint8_t> output(rawLength - bias);
        data.seekg(rawOffset - bias);
        if (!data.read(reinterpret_cast<char*>(output.data()), std::streamsize(output.size())))
        {
            return Result<std::vector<uint8_t>>::failure(make_error("Cannot read DOS resource"));
        }
        return Result<std::vector<uint8_t>>::success(std::move(output));
    }
}

auto ResourceBundle::try_dat_entry(ResourceDomain domain, unsigned id) const -> Result<std::vector<uint8_t>>
{
    if (!id || unsigned(domain) > 1)
    {
        return Result<std::vector<uint8_t>>::failure(make_error("Invalid DAT resource ID/domain"));
    }
    if (dr_resources && std::filesystem::exists(root_ / resource_pal_name))
    {
        if (domain != ResourceDomain::primary) { return Result<std::vector<uint8_t>>::failure(make_error("DOS resources have no secondary domain")); }
        return try_dr_entry(2, id);
    }
    return read_bundle(root_, 1, domain, id);
}

auto ResourceBundle::dat_entry(ResourceDomain domain, unsigned id) const -> std::vector<uint8_t>
{
    auto result = try_dat_entry(domain, id);
    if (!result)
    {
        fatal(result.error());
    }
    return std::move(result).value();
}

auto ResourceBundle::try_prg_image(ResourceDomain domain) const -> Result<std::vector<uint8_t>> { return read_bundle(root_, 2, domain); }

auto ResourceBundle::try_prg_entry(ResourceDomain domain, unsigned id) const -> Result<std::vector<uint8_t>>
{
    if (!id)
    {
        return Result<std::vector<uint8_t>>::failure(make_error("Invalid PRG resource ID"));
    }
    return read_bundle(root_, 2, domain, id);
}
}    //namespace s2ne
