#include "dr_opening.h"
#include "dr_stage.h"
#include "flic.h"
#include "new_game.h"
#include "prologue.h"

namespace s2ne
{
int run_dr_opening(const std::filesystem::path& root, const std::filesystem::path& interface_root)
{
    screen_width = 640;
    screen_height = 480;
    auto title = try_load_title(interface_root).value();
    auto menu = Menu::create(interface_root).value();
    auto setup = NewGameSetup::create(interface_root).value();
    struct OpeningSession
    {
        SDL_Window* window{};
        SDL_Renderer* renderer{};
        SDL_Texture* texture{};
        ~OpeningSession()
        {
            texture_resources.clear();
            SDL_DestroyTexture(texture);
            SDL_DestroyRenderer(renderer);
            SDL_DestroyWindow(window);
            SDL_Quit();
        }
    } session;
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS)) { fatal(SDL_GetError()); }
    if (!SDL_CreateWindowAndRenderer("S2NE --dr", 640, 480, SDL_WINDOW_RESIZABLE, &session.window, &session.renderer)) { fatal(SDL_GetError()); }
    session.texture = SDL_CreateTexture(session.renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STREAMING, 640, 480);
    if (!session.texture) { fatal(SDL_GetError()); }
    texture_resources.configure(interface_root);
    texture_resources.bind(session.renderer);
    texture_resources.initialize_font(interface_root / "chinese.ttf").value();
    texture_resources.initialize_small_font(interface_root / "chinese.ttf").value();
    configure_original_presentation(session.renderer, session.texture).value();
    auto movie = Flic::try_from_disc(interface_root, 21).value();
    unsigned movie_id = 21, caption_id = 0, stage_id = 0;
    enum class Page
    {
        movie,
        menu,
        setup,
        caption,
        engine
    };
    Page page = Page::movie;
    std::optional<ScrollText> caption;
    std::unique_ptr<Prologue> game;
    std::vector<uint8_t> image;
    uint64_t next = 0, last_tick = SDL_GetTicks();
    bool running = true, dirty = true;
    auto show_menu = [&]
    {
        image = title;
        if (page == Page::menu) { menu.draw(image); }
        else if (page == Page::setup) { image = setup.draw(title, menu); }
        dirty = true;
    };
    auto begin_caption = [&](unsigned id)
    {
        caption_id = id;
        auto background = load_dr_illustration(root, id).value();
        auto pcx = ResourceBundle(root).try_dr_entry(2, 30 + id).value();
        const size_t ink = pcx.size() - 768 + 255 * 3;
        caption.emplace(menu, ResourceBundle(root).try_dr_entry(1, 15).value(), id, std::move(background),
            std::array<uint8_t, 3>{ pcx[ink], pcx[ink + 1], pcx[ink + 2] });
        page = Page::caption;
    };
    auto begin_stage = [&](unsigned id)
    {
        stage_id = id;
        game = Prologue::create_dr(root, interface_root, setup.confirmed, id).value();
        game->enable_text_animation(2);
        game->enable_presentation_timing();
        texture_resources.configure(root);
        texture_resources.bind(session.renderer);
        texture_resources.initialize_font(interface_root / "chinese.ttf").value();
        texture_resources.initialize_small_font(interface_root / "chinese.ttf").value();
        page = Page::engine;
    };
    auto advance_movie = [&]
    {
        if (movie_id == 21)
        {
            movie = Flic::try_from_disc(interface_root, ++movie_id).value();
            next = 0;
        }
        else
        {
            page = Page::menu;
            show_menu();
        }
    };
    while (running)
    {
        SDL_Event event;
        while (SDL_PollEvent(&event))
        {
            if (event.type == SDL_EVENT_QUIT) { running = false; }
            const bool key = event.type == SDL_EVENT_KEY_DOWN;
            const bool click = event.type == SDL_EVENT_MOUSE_BUTTON_UP && event.button.button == SDL_BUTTON_LEFT;
            const bool confirm = click || (key && (event.key.key == SDLK_RETURN || event.key.key == SDLK_SPACE));
            if (page == Page::engine)
            {
                if (game->in_battle() && game->dr_script_busy()) { continue; }
                if (!game->in_battle())
                {
                    if (confirm) { game->advance(); }
                    continue;
                }
                if (event.type == SDL_EVENT_MOUSE_MOTION && legacy_event_coordinates(session.renderer, &event))
                {
                    game->mouse(event.motion.x, event.motion.y, false);
                }
                if (click && legacy_event_coordinates(session.renderer, &event)) { game->mouse(event.button.x, event.button.y, true); }
                if (event.type == SDL_EVENT_MOUSE_BUTTON_UP && event.button.button == SDL_BUTTON_RIGHT) { game->cancel_battle_selection(); }
                if (key)
                {
                    switch (event.key.key)
                    {
                    case SDLK_ESCAPE: game->cancel_battle_selection(); break;
                    case SDLK_RETURN:
                    case SDLK_SPACE: game->battle_confirm(); break;
                    case SDLK_TAB: game->battle_cycle_target(); break;
                    case SDLK_E: game->end_battle_turn(); break;
                    case SDLK_UP: game->pan(0, -32); break;
                    case SDLK_DOWN: game->pan(0, 32); break;
                    case SDLK_LEFT: game->pan(-32, 0); break;
                    case SDLK_RIGHT: game->pan(32, 0); break;
                    default: break;
                    }
                }
                continue;
            }
            if (page == Page::caption)
            {
                if (confirm || (key && event.key.key == SDLK_ESCAPE)) { caption->cancel(); }
                continue;
            }
            if (page == Page::movie)
            {
                if (confirm || (key && event.key.key == SDLK_ESCAPE)) { advance_movie(); }
                continue;
            }
            if (event.type == SDL_EVENT_MOUSE_MOTION && legacy_event_coordinates(session.renderer, &event))
            {
                if (page == Page::menu) { menu.mouse(event.motion.x, event.motion.y, false); }
                else
                {
                    setup.hover(event.motion.x, event.motion.y);
                }
                show_menu();
            }
            if (key && event.key.key == SDLK_ESCAPE)
            {
                if (page == Page::setup) { page = Page::menu; }
                else
                {
                    running = false;
                }
                show_menu();
                continue;
            }
            bool selected = key && (event.key.key == SDLK_RETURN || event.key.key == SDLK_SPACE);
            if (click && legacy_event_coordinates(session.renderer, &event))
            {
                if (page == Page::menu) { selected = menu.mouse(event.button.x, event.button.y, true); }
                else
                {
                    selected = setup.mouse(event.button.x, event.button.y, true);
                }
            }
            if (key && (event.key.key == SDLK_UP || event.key.key == SDLK_DOWN))
            {
                const int delta = event.key.key == SDLK_UP ? -1 : 1;
                if (page == Page::menu) { menu.move(delta); }
                else
                {
                    setup.move(delta);
                }
            }
            if (selected && page == Page::setup)
            {
                setup.confirm();
                begin_caption(1);
                continue;
            }
            if (selected && page == Page::menu)
            {
                if (menu.selected == 0) { page = Page::setup; }
                else if (menu.selected == 4) { running = false; }
                else
                {
                    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_INFORMATION, "S2NE --dr", "This build supports New Game only.", session.window);
                }
            }
            if (key || click) { show_menu(); }
        }
        const uint64_t now = SDL_GetTicks();
        const unsigned elapsed = unsigned(std::min<uint64_t>(now - last_tick, 100));
        last_tick = now;
        if (page == Page::caption)
        {
            caption->tick(elapsed);
            image = caption->draw();
            dirty = true;
            if (caption->done())
            {
                caption.reset();
                if (caption_id < 3) { begin_caption(caption_id + 1); }
                else
                {
                    begin_stage(caption_id == 3 ? 101u : 1u);
                }
            }
        }
        if (page == Page::engine)
        {
            game->try_tick(elapsed).value();
            if (game->dr_story_finished())
            {
                if (stage_id == 101) { begin_stage(102); }
                else
                {
                    begin_caption(4);
                }
            }
            else
            {
                image = game->draw(menu);
                dirty = true;
            }
        }
        if (page == Page::movie && now >= next)
        {
            auto frame = movie.try_next(image).value();
            if (!frame) { advance_movie(); }
            else
            {
                dirty = true;
                next = now + movie.delay;
            }
        }
        if (dirty && !image.empty())
        {
            if (!SDL_UpdateTexture(session.texture, nullptr, image.data(), 640 * 4) || !SDL_RenderClear(session.renderer)
                || !render_logical_frame(session.renderer, session.texture) || !SDL_RenderPresent(session.renderer)) { fatal(SDL_GetError()); }
            if (page == Page::engine) { game->frame_presented(); }
            dirty = false;
        }
        SDL_Delay(1);
    }
    return 0;
}
}    //namespace s2ne
