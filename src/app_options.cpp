#include "app_options.h"
#include "resource_bundle.h"
#include "resource_result.h"
#include <SDL3/SDL.h>
#include <stdexcept>
namespace s2ne
{
AppOptions::AppOptions(int argc, char** argv)
{
    dr_resources = false;
    resource_dat_name = "SUPERSP.DAT";
    resource_pal_name = "SUPERSP.PAL";
    resource_bin_name = "SUPERSP.BIN";
    resource_cel_name = "SUPERSP.CEL";
    stdio = argc > 1 && std::string_view(argv[1]) == "--stdio";
    if (!stdio)
    {
        if (argc > 2 || (argc > 1 && std::string_view(argv[1]).starts_with("--")))
        {
            throw std::runtime_error("Usage: S2NE [resources] or --stdio <resources> --save-root <new-directory> [--load <save>] [--headless-speed]");
        }
        return;
    }
    if (argc < 5 || std::string_view(argv[3]) != "--save-root")
    {
        throw std::runtime_error("--stdio requires resources and --save-root <new-directory>");
    }
    stdioSaveRoot = std::filesystem::absolute(std::filesystem::u8path(argv[4]));
    for (int i = 5; i < argc; ++i)
    {
        const std::string_view argument(argv[i]);
        if (argument == "--headless-speed" && !headlessSpeed) { headlessSpeed = true; }
        else if (argument == "--load" && stdioInitialSave.empty() && i + 1 < argc)
        {
            stdioInitialSave = std::filesystem::absolute(std::filesystem::u8path(argv[++i]));
        }
        else
        {
            throw std::runtime_error("Unexpected or repeated --stdio argument");
        }
    }
}
std::filesystem::path AppOptions::resource_root(int argc, char** argv) const
{
    const int resourceArgument = stdio ? 2 : 1;
    if (argc > resourceArgument)
    {
        const auto path = std::filesystem::absolute(std::filesystem::u8path(argv[resourceArgument]));
        if (std::filesystem::is_regular_file(path / resource_pal_name) || std::filesystem::is_regular_file(path / "content.json")) { return path; }
        if (path.filename() == "dr" || path.filename() == "s1") { return path; }
        return default_content_root(path);
    }
    auto root = std::filesystem::current_path();
    if (std::filesystem::exists(default_content_root(root) / resource_pal_name)) { return default_content_root(root); }
    auto candidate = std::filesystem::u8path(SDL_GetBasePath());
    while (!candidate.empty())
    {
        if (std::filesystem::exists(default_content_root(candidate) / resource_pal_name)) { return default_content_root(candidate); }
        const auto parent = candidate.parent_path();
        if (parent == candidate) { break; }
        candidate = parent;
    }
    return root;
}
}    //namespace s2ne
