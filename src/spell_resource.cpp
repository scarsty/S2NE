#include "spell_resource.h"

namespace s2ne
{
auto read_spell_metadata(const std::filesystem::path& root, unsigned skill, unsigned cursor) -> Result<SpellEntry>
{
    auto pal = read_shared_resource(root / "SUPERSP.PAL");
    if (!pal)
    {
        return Result<SpellEntry>::failure(pal.error());
    }
    auto bin = read_shared_resource(root / "SUPERSP.BIN");
    if (!bin)
    {
        return Result<SpellEntry>::failure(bin.error());
    }
    auto cel = read_shared_resource(root / "SUPERSP.CEL");
    if (!cel)
    {
        return Result<SpellEntry>::failure(cel.error());
    }
    ResourceReader p(pal.value()), b(bin.value()), c(cel.value());
    unsigned raw_table = p.number(920, 4), raw_base = p.number(808, 4);
    if (!p)
    {
        return Result<SpellEntry>::failure(p.error());
    }
    if (raw_table < 20 || raw_base < 56)
    {
        return Result<SpellEntry>::failure(make_error("Invalid spell table address"));
    }
    size_t table = raw_table - 20, base = raw_base - 56;
    unsigned count = b.number(table);
    if (!count || skill < 1 || skill > count || !b.extent(table + 2, size_t(count) * 4))
    {
        return Result<SpellEntry>::failure(make_error("Invalid spell dispatch extent"));
    }
    SpellEntry out;
    out.visual = b.number(table + 2 + skill - 1, 1);
    out.dispatch = b.number(table + 2 + count + skill - 1, 1);
    out.color = b.number(table + 2 + count * 2 + skill - 1, 1);
    out.tint = b.number(table + 2 + count * 3 + skill - 1, 1);
    const unsigned resolved = out.visual + cursor;
    if (c.number(base) < resolved + 1)
    {
        return Result<SpellEntry>::failure(make_error("Missing spell entry"));
    }
    size_t offset = c.number(base + 2 + resolved * 8, 4), length = c.number(base + 6 + resolved * 8, 4);
    if (!c)
    {
        return Result<SpellEntry>::failure(c.error());
    }
    if (base > cel.value().size() || offset > cel.value().size() - base || length > cel.value().size() - base - offset)
    {
        return Result<SpellEntry>::failure(make_error("Invalid spell entry extent"));
    }
    out.bytes.assign(cel.value().begin() + base + offset, cel.value().begin() + base + offset + length);
    return Result<SpellEntry>::success(std::move(out));
}

auto read_spell_entry(const std::filesystem::path& root, unsigned skill, unsigned /*visual*/, unsigned /*color*/, unsigned /*amount*/, unsigned /*dispatch*/, unsigned cursor) -> Result<std::vector<uint8_t>>
{
    auto loaded = read_spell_metadata(root, skill, cursor);
    if (!loaded)
    {
        return Result<std::vector<uint8_t>>::failure(loaded.error());
    }
    return Result<std::vector<uint8_t>>::success(std::move(loaded.value().bytes));
}
}    //namespace s2ne
