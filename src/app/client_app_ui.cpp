// ClientApp: The in-game UI frame (draw_ui).

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <format>

#include "app/client_app_internal.h"
#include "app/crew_actors.h"
#include "app/lua_ui_windows.h"
#include "core/env.h"
#include "core/web_url.h"
#include "platform/open_folder.h"

namespace hailstone::app::client_internal {

namespace {

void append_action_messages(ActionsUi& actions, ui::ChatView& chat) {
    for (auto& [text, color] : actions.take_messages())
        chat.add(color == 0xd ? ui::ChatChannel::Error : ui::ChatChannel::System, text, 0, color);
}

// The Crew window's peer table helpers. The layout follows the crew heartbeat peer tables players are
// used to (Name / HP / Mana / Dist, click a name to focus that character): the native table keeps that
// shape and widens it with endurance, zone and the buff count the actors mesh now publishes.

bool crew_ci_equals(std::string_view a, std::string_view b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](unsigned char x, unsigned char y) {
               return std::tolower(x) == std::tolower(y);
           });
}

std::string crew_lower(std::string_view s) {
    std::string out(s);
    for (char& ch : out) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return out;
}

// A percent for a peer-table cell, or -1 when the character has no such pool (no maximum known).
int crew_pct(std::int64_t cur, std::int64_t max) {
    if (max <= 0) return -1;
    return static_cast<int>(std::clamp<std::int64_t>(cur * 100 / max, 0, 100));
}

void crew_pct_text(int pct) {
    if (pct < 0) {
        ImGui::TextUnformatted("-");
        return;
    }
    const ImVec4 color = pct > 50 ? ImVec4(0.35f, 0.85f, 0.35f, 1.0f)
                         : pct > 25 ? ImVec4(0.95f, 0.80f, 0.25f, 1.0f)
                                    : ImVec4(0.95f, 0.30f, 0.25f, 1.0f);
    ImGui::TextColored(color, "%d%%", pct);
}

// A buff's remaining time from the publisher's tics (6 s each, negative permanent), as h:mm:ss / m:ss.
std::string crew_buff_left(std::int32_t tics) {
    if (tics < 0) return "Permanent";
    const std::int64_t secs = static_cast<std::int64_t>(tics) * 6;
    if (secs >= 3600) return std::format("{}:{:02}:{:02}", secs / 3600, (secs % 3600) / 60, secs % 60);
    return std::format("{}:{:02}", secs / 60, secs % 60);
}

bool crew_buff_expiring(std::int32_t tics) { return tics >= 0 && tics * 6 < 300; }

} // namespace

void ClientApp::update_screen_picture() {
    // The server of the pictures: the one picked on the login screen, else this login's.
    const std::string id = screen_ == Screen::Login ? ui::selected_profile_id(login_view_) : server_profile_.id;
    const std::filesystem::path server_dir =
        id.empty() ? std::filesystem::path() : profile_assets_dir(id, login_view_.servers_dir) / ui::kPictureFolder;
    bool pick = server_dir.string() != pictures_source_;
    if (screen_ != picture_screen_) {
        pick |= (screen_ == Screen::Login) || (screen_ == Screen::Loading && picture_screen_ == Screen::InGame);
        picture_screen_ = screen_;
    }
    if (pick) {
        pictures_source_ = server_dir.string();
        pictures_ = ui::screen_pictures(platform::ui_packs_dir() / ui::kPictureFolder, server_dir, // files added since
                                        platform::pictures_dir());
        picture_.clear();
        if (!pictures_.empty())
            picture_ = pictures_[std::uniform_int_distribution<std::size_t>(0, pictures_.size() - 1)(picture_rng_)];
    }
    loading_view_.picture = {};
    picture_behind_ = false;
    // Not in the game (but while the zone settles behind the loading overlay), nor over character select's scene.
    if ((screen_ == Screen::InGame && !zone_settling()) || pre_game_scene() || picture_.empty() || !ui_textures_)
        return;
    // The loading overlay draws over the zone settling behind it; every other screen has the picture beneath it,
    // drawn last in draw_ui (draw_screen_picture_behind).
    if (screen_ == Screen::InGame || (screen_ == Screen::Loading && loading_view_.waiting)) {
        if (const ui::UiTextures::Texture* t = ui_textures_->picture(picture_))
            loading_view_.picture = {t->id, t->width, t->height, splash_fx_for(picture_)};
    } else {
        picture_behind_ = true;
    }
}

void ClientApp::draw_screen_picture_behind() {
    // After the screen's actions: Log in and another game folder read the server files again
    // (reload_server_files), which frees the UI art the picture's texture belongs to. A draw list given the old
    // texture before then would be rendered with it freed (a crash in the Vulkan driver).
    if (!picture_behind_ || !ui_textures_) return;
    if (const ui::UiTextures::Texture* t = ui_textures_->picture(picture_))
        ui::draw_screen_picture(ImGui::GetBackgroundDrawList(),
                                {t->id, t->width, t->height, splash_fx_for(picture_)});
}

const ui::SplashFx* ClientApp::splash_fx_for(const std::filesystem::path& picture) {
    const auto sidecars = ui::splash_sidecars(picture);
    if (!sidecars) return nullptr;
    if (!splash_layer_) splash_layer_ = std::make_unique<SplashLayer>(vk_, shader_dir_);
    return splash_layer_->fx_for(*sidecars);
}

bool ClientApp::update_in_game_ui(AbilityView& ability) {
    // Keep simulation and command handling on the game frame clock while the HUD may reuse its last image.
    // A bank window hiding closes every bag window (CBankWnd::OnShow @0x627760 -> CContainerMgr::CloseAllContainers
    // @0x65d4e0), carried bags too, each with its close wave. Checked every frame so a hide still closes them when
    // no key or click follows.
    if (item_ui_) prune_bag_windows(*conn_);
    if (stats_ui_) stats_ui_->update(*conn_);
    // The rebuild freed last frame's player, which UiHost still points at until update_ui_host. The socials and hot
    // buttons below run commands that reach it (a /doability by name, a plugin's use_ability).
    ui_host_.character = stats_ui_ ? stats_ui_->character() : nullptr;
    if (actions_ui_ && player_ready_) {
        const auto* character = stats_ui_ ? stats_ui_->character() : nullptr;
        ability = ability_view();
        actions_ui_->update(*conn_, character, ability);
        append_action_messages(*actions_ui_, game_view_.chat);
    }

    bool refresh = false;
    conn_->set_target_of_target_open(ui_api_ && ui_api_->shown("TargetOfTargetWindow"));
    if (auto toggle = conn_->take_window_toggle()) {
        refresh = true;
        if (*toggle == "spellbook") {
            // /book: the book follows the command's open flag through CSpellBookWnd's rules.
            if (conn_->spellbook_open()) {
                if (!conn_->spell_book_open()) conn_->open_spell_book();
            } else if (conn_->spell_book_open()) {
                conn_->close_spell_book();
            }
        } else if (toggle->starts_with("tip:")) {
            // CTipWnd::Activate(tip, 0) on the context tip window: the duel tip (0x1a), the death tip (0x1f).
            const int tip = *toggle == "tip:duel" ? 0x1a : std::atoi(toggle->c_str() + 4);
            if (ui_api_) ui_api_->activate_tip(tip);
        } else if (*toggle == "raid") {
            // /raidwindow: the raid key's toggle, the UI pack's RaidWindow when it draws one.
            if (ui_api_ && ui_api_->replaces("RaidWindow")) ui_api_->toggle("RaidWindow");
            else social_ui_.toggle_raid();
        } else if (toggle->starts_with("targetoftarget:")) {
            // Leadership_ActivateAbility 0xe / 0x1d: CTargetOfTargetWnd's Show.
            if (ui_api_) ui_api_->show("TargetOfTargetWindow", toggle->back() == '1');
        } else if (toggle->starts_with("show:")) {
            // A window the game shows itself (OP_TaskDescription's open flag: CTaskWnd's Show(1, 1, 1)).
            if (ui_api_) ui_api_->show(toggle->substr(5), true);
        }
    }
    conn_->set_spellbook_open(conn_->spell_book_open()); // /book's flag follows the book (it closes itself)
    for (int tip : conn_->take_context_tips()) // the connection's events' context tips
        if (ui_api_ && ui_api_->activate_tip(tip)) refresh = true;
    for (const auto& request : conn_->take_server_window_requests()) {
        if (!ui_api_ || !conn_->in_zone_before_exit()) continue;
        const bool show = request.visibility == net::WindowVisibility::Show ||
            (request.visibility == net::WindowVisibility::Toggle && !ui_api_->window_shown(request.window));
        refresh |= ui_api_->show_window(request.window, show);
    }
    for (const std::string& url : conn_->take_web_links()) {
        open_server_link(url);
        refresh = true;
    }
    social_ui_.update(*conn_);
    if (spell_ui_ && spell_ui_->update(*conn_)) refresh = true;
    return refresh;
}

void ClientApp::draw_ui(float fps, const AbilityView& ability) {
    fps_ = fps;
    update_screen_picture();
    switch (screen_) {
    case Screen::Login: {
        login_view_.session_ticket_available = login_token_session_.available(login_view_.host, login_view_.port);
        // The interface picked for the server on this screen is the one it shows in: the picked server's (or the one
        // chosen in its Interface list), switched to at once rather than at the login (its Lua state is not running
        // here: draw_ui comes before the UI's frame).
        if (!login_view_.transient && !login_view_.busy)
            if (const ui::UiPack* pack = ui::find_ui_pack(ui_packs_, login_view_.ui); pack && pack->id != ui_name_)
                use_ui_pack(pack->id);
        // The user interface's own login screen (app/lua_ui_pregame.cpp) stands in for the client's when its script
        // draws it; its buttons come back as the same actions.
        ui::LoginAction action = ui::LoginAction::None;
        if (ui_api_ && ui_api_->replaces("LoginScreen")) {
            if (ui_host_.login_action) action = static_cast<ui::LoginAction>(*ui_host_.login_action);
            ui_host_.login_action.reset();
        } else {
            action = ui::login_screen(login_view_);
        }
        switch (action) {
        case ui::LoginAction::Submit: start_login(); break;
        case ui::LoginAction::Quit: quit_ = true; break;
        case ui::LoginAction::None: break;
        default: login_action(action); break;
        }
        break;
    }
    case Screen::Servers: {
        // The user interface's stock server select (app/lua_ui_login.cpp) stands in for the client's own when its
        // script runs; its buttons come back as the same actions.
        ui::ServerSelectAction action = ui::ServerSelectAction::None;
        if (ui_api_ && ui_api_->replaces("serverselect")) {
            if (ui_host_.server_select_action) action = static_cast<ui::ServerSelectAction>(*ui_host_.server_select_action);
            ui_host_.server_select_action.reset();
        } else {
            action = ui::server_select_screen(server_view_);
        }
        switch (action) {
        case ui::ServerSelectAction::Play:
            if (login_ && server_view_.selected >= 0 && server_view_.selected < static_cast<int>(server_rows_.size())) {
                const auto row = static_cast<std::size_t>(server_view_.selected);
                // The world played last on this login server: the stock server select's quick connect.
                config_.set(world_key("last_world"), server_view_.servers[row].name);
                config_.save(config_path_);
                server_view_.busy = true;
                server_view_.status = {"Asking the server to let you in...", false};
                login_->request_play(servers_[server_rows_[row]].id);
            }
            break;
        case ui::ServerSelectAction::Favorite:
            toggle_favorite_world(server_view_.favorite_row);
            server_view_.favorite_row = -1;
            break;
        case ui::ServerSelectAction::Back: back_to_login("", false); break;
        default: break;
        }
        draw_kick_question();
        break;
    }
    case Screen::Characters: {
        screen_keys();
        if (screen_ != Screen::Characters) break;
        char_view_.scene = pre_game_scene();
        // The user interface's own character select (app/lua_ui_pregame.cpp) stands in for the client's when its
        // script draws it.
        auto action = ui::CharacterSelectAction::None;
        if (ui_api_ && ui_api_->replaces("CharacterListWnd")) {
            if (ui_host_.char_select_action)
                action = static_cast<ui::CharacterSelectAction>(*ui_host_.char_select_action);
            ui_host_.char_select_action.reset();
        } else {
            action = ui::character_select_screen(char_view_, [this](std::uint32_t id) { return ui_host_.class_colors.color(id); });
        }
        // HAILSTONE_CHAR_CREATE=1 (testing): the character creation once the creation tables are in.
        static bool test_create = hailstone::core::env("CHAR_CREATE") != nullptr;
        if (test_create && conn_->char_create_data()) {
            test_create = false;
            action = ui::CharacterSelectAction::Create;
        }
        auto selected = [&]() -> std::string {
            return char_view_.selected >= 0 && char_view_.selected < static_cast<int>(char_view_.characters.size())
                       ? char_view_.characters[static_cast<std::size_t>(char_view_.selected)].name
                       : std::string();
        };
        switch (action) {
        case ui::CharacterSelectAction::EnterWorld:
            char_view_.status = {};
            note_entered_character(selected());
            conn_->enter_world(selected());
            break;
        case ui::CharacterSelectAction::ReturnHome:
            // only for a character the list lets go home: world drops the connection otherwise
            if (char_view_.selected >= 0 && char_view_.selected < static_cast<int>(char_view_.characters.size()) &&
                char_view_.characters[static_cast<std::size_t>(char_view_.selected)].can_go_home) {
                char_view_.status = {};
                note_entered_character(selected());
                conn_->enter_world(selected(), true);
            }
            break;
        case ui::CharacterSelectAction::Delete:
            conn_->delete_character(selected());
            char_view_.busy = true;
            break;
        case ui::CharacterSelectAction::Create:
            if (!conn_->has_character_slot()) break;
            create_view_ = {};
            create_choice_ = {}; // the model is dressed for creation again
            char_create_look_ = {};
            // The combinations the account's expansions allow (0x7f2d00, as the stock page's): the race, class,
            // deity and start zone lists all come from these.
            if (const auto& data = conn_->char_create_data()) {
                for (const auto& c : data->combos) {
                    if (!net::char_create_allowed(c, conn_->world_expansions()) || !game::is_playable_race(c.race)) continue;
                    ui::CreateOption o{c.race, c.class_, c.deity, c.zone, {}, {}};
                    for (const auto& a : data->allocations)
                        if (a.index == c.allocation_index) o.base = a.base, o.points = a.points;
                    create_view_.options.push_back(o);
                }
            }
            create_view_.deity_name = [this](std::uint32_t d) { return conn_ ? deity_desc(*conn_, d) : std::string(); };
            if (create_view_.options.empty())
                create_view_.status = {"The server has not sent its character creation tables.", true};
            screen_ = Screen::Create;
            break;
        case ui::CharacterSelectAction::Back:
        case ui::CharacterSelectAction::Logout: back_to_login("", false); break;
        default: break;
        }
        break;
    }
    case Screen::Create: {
        screen_keys();
        if (screen_ != Screen::Create) break;
        // The user interface's stock character creation (app/lua_ui_login.cpp) stands in for the client's own when its
        // script runs: it sends the name for approval itself (UiHost::char_create_submit) or goes back.
        if (ui_api_ && ui_api_->replaces("CharacterCreation")) break;
        // OP_RandomNameGenerator's answer goes in the name.
        if (auto random = conn_->take_random_name()) {
            create_view_.name = *random;
            create_view_.name_pending = false;
        }
        create_view_.scene = pre_game_scene();
        ui::create_normalize(create_view_);
        // Hidden while the customization window shows on the model (CC_Appearance_Button's Show(0, 1, 1)).
        if (ui_host_.customization_shown) break;
        // The user interface's own creation window (app/lua_ui_pregame.cpp) stands in for the client's screen when
        // its script draws it; its buttons come back as the screen's actions.
        auto create_action = ui::CharacterCreateAction::None;
        if (ui_api_ && ui_api_->replaces("CharacterCreateScreen")) {
            if (ui_host_.char_create_action)
                create_action = static_cast<ui::CharacterCreateAction>(*ui_host_.char_create_action);
            ui_host_.char_create_action.reset();
        } else {
            create_action = ui::character_create_screen(create_view_,
                [this](std::uint32_t id) { return ui_host_.class_colors.color(id); });
        }
        switch (create_action) {
        case ui::CharacterCreateAction::Create: {
            auto& v = create_view_;
            if (!ui::create_ready(v)) break;
            // Names are capitalised: first letter upper case, the rest lower case.
            std::string name;
            for (char ch : v.name)
                if (std::isalpha(static_cast<unsigned char>(ch))) name.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
            if (!name.empty()) name[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(name[0])));
            v.name = name;
            const auto& o = v.options[static_cast<std::size_t>(v.option)];
            const auto& data = *conn_->char_create_data();
            for (const auto& c : data.combos) {
                if (c.race == o.race && c.class_ == o.class_id && c.deity == o.deity && c.zone == o.start_zone) {
                    if (auto cc = net::default_char_create(data, c, v.gender)) {
                        // the stats as the player spent them (STR, DEX, AGI, STA, INT, WIS, CHA)
                        auto stat = [&](std::size_t i) { return static_cast<std::uint32_t>(v.stats[i]); };
                        cc->str = stat(0), cc->dex = stat(1), cc->agi = stat(2), cc->sta = stat(3);
                        cc->int_ = stat(4), cc->wis = stat(5), cc->cha = stat(6);
                        // Send_OP_CharacterCreate: the face, hair, beard, eyes, heritage, tattoo and details are the
                        // model player's.
                        if (const game::Spawn* m = model_player()) {
                            const game::Appearance& a = m->appearance;
                            cc->face = a.face, cc->hair_style = a.hair_style, cc->hair_color = a.hair_color;
                            cc->beard = a.beard, cc->beard_color = a.beard_color;
                            cc->eye_color1 = a.eye_color1, cc->eye_color2 = a.eye_color2;
                            cc->drakkin_heritage = a.drakkin_heritage, cc->drakkin_tattoo = a.drakkin_tattoo;
                            cc->drakkin_details = a.drakkin_details;
                        }
                        conn_->create_character(name, *cc);
                        creating_ = true;
                        v.busy = true;
                        v.status = {"Creating " + name + "...", false};
                    }
                    break;
                }
            }
            break;
        }
        case ui::CharacterCreateAction::Cancel: screen_ = Screen::Characters; break;
        case ui::CharacterCreateAction::Appearance:
            if (ui_api_) ui_api_->show("PlayerCustomizationWnd", true);
            break;
        default: break;
        }
        break;
    }
    case Screen::Loading:
        // The same screen as the zone settling behind it (ui::loading_overlay), so it goes on unchanged after the
        // zone-in; the disconnected screen (no waiting) stays a window.
        // While the server plugins' question waits, the frame draws it beneath the question, after the other windows
        // (ClientApp::run).
        if (loading_view_.waiting) {
            if (!loading_under_question_) ui::loading_overlay(loading_view_);
        } else {
            ui::loading_screen(loading_view_);
        }
        break;
    case Screen::InGame: {
        if (const auto& placement = conn_->placement(); placement.active()) {
            const auto mode = static_cast<game::PlaceMode>(placement.mode());
            const bool allowed = placement.code() == 0;
            const char* name = mode == game::PlaceMode::Wall ? "Wall" : mode == game::PlaceMode::Free ? "Free" :
                               mode == game::PlaceMode::Collision ? "Collision" : "Cursor";
            ImGui::SetNextWindowPos(ImVec2(view_area_.x + view_area_.w * 0.5f, view_area_.y + 14.0f),
                                    ImGuiCond_Always, ImVec2(0.5f, 0.0f));
            ImGui::SetNextWindowBgAlpha(0.75f);
            constexpr auto flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                                   ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoInputs |
                                   ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav;
            if (ImGui::Begin("##HousingPlacement", nullptr, flags)) {
                ImGui::TextColored(allowed ? ImVec4(0.36f, 1.0f, 0.5f, 1.0f) : ImVec4(1.0f, 0.4f, 0.3f, 1.0f),
                                   "%s placement | %s", name, allowed ? "Ready" : "Blocked");
                if (gamepad_ && gamepad_->active() && gamepad_->mode() == PadMode::Cursor) {
                    ImGui::TextUnformatted("A place   B cancel   D-pad Up mode   LB/RB rotate");
                    if (mode == game::PlaceMode::Free) ImGui::TextUnformatted("Right stick adjusts height");
                } else {
                    ImGui::TextUnformatted("Click to place   Esc cancel   Ctrl rotate   Alt resize");
                    if (mode == game::PlaceMode::Free) ImGui::TextUnformatted("Mouse wheel adjusts height");
                }
            }
            ImGui::End();
        }
        const auto& world = conn_->world();
        auto& hud = game_view_.hud;
        hud.zone = conn_->zone_display_name();
        if (hud.zone.empty()) hud.zone = world.zone_short_name;
        glm::vec3 loc = game::world_to_server(feet_ + glm::vec3(0, 0, floor_offset_));
        hud.x = loc.x;
        hud.y = loc.y;
        hud.z = loc.z;
        hud.heading = game::yaw_to_heading(yaw_) * 360.0f / 512.0f;
        hud.fps = fps;
        hud.connected = conn_->state() == net::ConnectionState::InZone || conn_->state() == net::ConnectionState::Camping;
        hud.connection = conn_->state() == net::ConnectionState::Camping ? "Camping" : "Connected";
        // Only spawn_list_window reads it: not built (a name string per spawn) while that window is closed.
        game_view_.spawns.spawns.clear();
        if (game_view_.dev_windows && game_view_.show_spawns) {
            for (const auto& [id, s] : world.spawns) {
                if (id == world.player_id) continue;
                game_view_.spawns.spawns.push_back(
                    {id, game::display_name(s.name), s.level, glm::distance(s.position, camera_.position)});
            }
        }
        const auto& ps = conn_->player_status();
        auto& pv = game_view_.player;
        if (const auto* me = world.player()) pv.name = me->name;
        pv.level = ps.level;
        pv.hp = conn_->own_hp().cur; // the items' HP included (GameConnection::own_hp)
        pv.max_hp = conn_->own_hp().max;
        pv.mana = ps.mana;
        pv.max_mana = ps.max_mana;
        pv.endurance = ps.endurance;
        pv.max_endurance = ps.max_endurance;
        pv.exp = ps.exp;
        pv.sitting = conn_->sitting();
        pv.attacking = conn_->auto_attack();
        pv.dead = ps.dead;
        auto& tv = game_view_.target;
        tv = {};
        if (auto it = world.spawns.find(world.target_id); it != world.spawns.end()) {
            const auto& t = it->second;
            tv.has_target = true;
            tv.name = game::spawn_label(t);
            tv.level = t.level;
            tv.hp_percent = t.hp_percent;
            const game::Con con = game::con_level(t, ps.level, conn_->pvp_rules());
            tv.con_rgb = game::con_rgb(con);
            tv.is_corpse = t.is_corpse;
            tv.is_self = it->first == world.player_id;
            if (tv.is_self) tv.con_rgb = 0xffffff;
            // Hailstone's Con Labels (game/accessibility.h): the con colour in words too.
            if (accessibility_.con_labels && !tv.is_self && !t.is_corpse) tv.con_label = game::con_colour_name(con);
            tv.distance = glm::distance(t.position, feet_ + glm::vec3(0, 0, floor_offset_));
        }
        game_view_.respawn = {};
        if (!(ui_api_ && ui_api_->replaces("RespawnWnd")))
            if (const auto& rw = conn_->respawn_window()) {
                for (const auto& o : rw->options)
                    if (conn_->respawn_option_available(o.id)) game_view_.respawn.options.emplace_back(o.id, o.name);
                game_view_.respawn.seconds_left = static_cast<std::uint32_t>((conn_->respawn_ms_left() + 999) / 1000);
                game_view_.respawn.ready = conn_->respawn_ready();
            }
        game_view_.spawns.selected_id = world.target_id;
        auto actions = ui::in_game_overlay(game_view_, [this](std::uint32_t id) { return ui_host_.class_colors.color(id); });
        draw_items();
        draw_world_container();
        if (stats_ui_) stats_ui_->draw(*conn_, ui_host_.class_colors);
        progress_ui_.draw(*conn_);
        market_ui_.draw(*conn_, game_view_.dev_windows);
        staff_petition_window_.draw(*conn_, staff_petition_open_);
        soulmark_ui_.draw(*conn_);
        if (actions_ui_ && player_ready_) {
            const game::mechanics::Character* ch = stats_ui_ ? stats_ui_->character() : nullptr;
            actions_ui_->draw(*conn_, ch, ability);
            append_action_messages(*actions_ui_, game_view_.chat);
            if (actions_ui_->take_attack_toggle()) {
                if (conn_->toggle_auto_attack()) face_target();
            }
        }
        group_ui_.draw(*conn_, ui_host_.class_colors);
        social_ui_.draw(*conn_, ui_host_.class_colors);
        if (spell_ui_) {
            spell_ui_->draw(*conn_, stats_ui_ ? stats_ui_->character() : nullptr);
            if (opts_.auto_cast != 0 && player_ready_) {
                // Testing: 6 s after zoning in cast gem N (or, for -1, open the
                // book); with --screenshot and no --frames, save the screen
                // 0.8 s later and quit.
                auto now = Clock::now();
                if (in_zone_since_ == Clock::time_point{}) in_zone_since_ = now;
                bool scribed = true;
                if (opts_.auto_scribe && now - in_zone_since_ > std::chrono::seconds(3)) {
                    auto_scribe(now);
                    scribed = scribe_step_ == 4 && now - scribe_at_ > std::chrono::seconds(2);
                }
                if (now - in_zone_since_ > std::chrono::seconds(6) && !auto_cast_done_ && scribed) {
                    if (opts_.auto_cast > 0) {
                        if (conn_->world().target_id == 0) conn_->set_target(conn_->world().player_id);
                        conn_->cast_gem(opts_.auto_cast - 1);
                    }
                    else spell_ui_->toggle_book();
                    auto_cast_done_ = true;
                }
                if (auto_cast_done_ && !opts_.screenshot.empty() && opts_.frames == 0) {
                    if (now - in_zone_since_ > std::chrono::milliseconds(6800) && !auto_shot_) {
                        vk_.request_screenshot(opts_.screenshot);
                        auto_shot_ = true;
                    }
                    if (now - in_zone_since_ > std::chrono::milliseconds(7600)) quit_ = true;
                }
            }
        }
        if (actions.chat_submit) conn_->send_command(*actions.chat_submit);
        draw_character_import();
        if (actions.target_spawn) conn_->set_target(*actions.target_spawn);
        if (actions.clear_target) conn_->set_target(0);
        if (actions.consider) conn_->consider();
        if (actions.toggle_sit) conn_->sit_toggle();
        if (actions.respawn) conn_->choose_respawn(*actions.respawn);
        if (actions.toggle_attack) {
            if (conn_->toggle_auto_attack()) face_target();
        }
        if (actions.camp) conn_->camp();
        if (actions.disconnect) back_to_login("Disconnected.", false);
        break;
    }
    }
    draw_crew_window();
    draw_screen_picture_behind();
}

void ClientApp::spawn_control_window(std::size_t entry) {
    if (entry >= crew_entries_.size() || entry >= crew_entry_paths_.size()) return;
    const DriveObserveFile& file = crew_entries_[entry];
#if defined(_WIN32)
    const std::filesystem::path exe = platform::install_dir() / "hailstone.exe";
#else
    const std::filesystem::path exe = platform::install_dir() / "hailstone";
#endif
    std::vector<std::string> args{exe.string(), "--drive-file", crew_entry_paths_[entry].string()};
    const std::string game_dir = file.game_dir.empty() ? opts_.game_dir : file.game_dir;
    if (!game_dir.empty()) args.insert(args.end(), {"--game-dir", game_dir});
    if (!opts_.classic_dir.empty()) args.insert(args.end(), {"--classic-dir", opts_.classic_dir});
    std::string error;
    if (box_clients_.start(args, error))
        log::info("crew: started a control window for {}", file.character);
    else
        log::warn("crew: could not start a control window for {}: {}", file.character, error);
}

void ClientApp::draw_crew_window() {
    if (!crew_window_open_) return;
    if (Clock::now() - crew_entries_at_ > std::chrono::seconds(2)) refresh_crew_entries();
    ImGui::SetNextWindowSize(ImVec2(720.0f, 360.0f), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Crew", &crew_window_open_)) {
        ImGui::End();
        return;
    }
    // Clicks are remembered and acted on after the table (and window) end: taking a character rebuilds
    // the connection this draw is still reading.
    std::string focus_name;
    bool release_clicked = false;
    int action_entry = -1; // a crew_entries_ index whose Control/View/Interact button was clicked
    bool action_interact = false;
    int spawn_entry = -1;

    if (viewing_observe_ || viewing_control_) {
        ImGui::Text("%s %s", viewing_control_ ? "Controlling" : interacting_observe_ ? "Interacting with" : "Observing",
                    conn_ ? conn_->character_name().c_str() : "");
        ImGui::SameLine();
        if (ImGui::Button("Release")) release_clicked = true;
        ImGui::Separator();
    }

    // The peer table's rows, from the native crew mesh (hs:crew): every connected graphical and
    // headless client on this server publishes its status and buffs there (crew_actors.h). "" as the
    // self name keeps this host's own (possibly parked) character in the list, as in the box swap.
    std::vector<CrewStatusPeer> status_peers;
    std::vector<CrewBuffPeer> buff_peers;
    if (automation_ && automation_->crew().supported()) {
        const std::string& server = parked_conn_ ? parked_server_name_ : char_view_.server_name;
        const std::string profile =
            parked_conn_ && !parked_files_profile_.empty() ? parked_files_profile_ : files_profile_;
        status_peers = automation_->crew().status_for("", server, profile);
        buff_peers = automation_->crew().buffs_for("", server, profile);
    }

    struct CrewRow {
        std::string key;
        std::string name;
        int status_idx = -1;
        int buffs_idx = -1;
        int drive_idx = -1; // crew_entries_ index: a headless this window can take, -1 none
    };
    std::vector<CrewRow> rows;
    auto row_for = [&](std::string_view name) -> CrewRow& {
        const std::string key = crew_lower(name);
        for (CrewRow& row : rows)
            if (row.key == key) return row;
        rows.push_back(CrewRow{key, std::string(name)});
        return rows.back();
    };
    for (std::size_t i = 0; i < status_peers.size(); ++i)
        row_for(status_peers[i].name).status_idx = static_cast<int>(i);
    for (std::size_t i = 0; i < buff_peers.size(); ++i) row_for(buff_peers[i].name).buffs_idx = static_cast<int>(i);
    for (std::size_t i = 0; i < crew_entries_.size(); ++i) {
        if (crew_entries_[i].character.empty()) continue;
        row_for(crew_entries_[i].character).drive_idx = static_cast<int>(i);
    }
    std::sort(rows.begin(), rows.end(), [](const CrewRow& a, const CrewRow& b) {
        return crew_lower(a.name) < crew_lower(b.name);
    });

    // This window's own place, for the Dist column of peers in the same zone and instance.
    const CrewStatus* expanded_status = nullptr;
    const CrewBuffPeer* expanded_buffs = nullptr;
    std::string expanded_name;
    const bool have_place = conn_ && conn_->in_zone() && conn_->world().player() != nullptr;
    const glm::vec3 my_pos = have_place ? conn_->world().player()->position : glm::vec3{};

    if (rows.empty()) {
        const std::string where = "No headless characters in " + (platform::data_dir() / "run").string();
        ImGui::TextUnformatted(where.c_str());
        ImGui::TextUnformatted("Start one with --drive-observe or --drive-control and --drive-file <folder>/drive-<name>.txt,");
        ImGui::TextUnformatted("or restart a downed crew member with /crew launch <name>.");
    } else {
        ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(8.0f, 2.0f));
        const bool table = ImGui::BeginTable("##CrewPeers", 8,
                                             ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders |
                                                 ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingStretchProp);
        if (table) {
            ImGui::TableSetupColumn("Name");
            ImGui::TableSetupColumn("HP");
            ImGui::TableSetupColumn("Mana");
            ImGui::TableSetupColumn("End");
            ImGui::TableSetupColumn("Dist");
            ImGui::TableSetupColumn("Zone");
            ImGui::TableSetupColumn("Buffs");
            ImGui::TableSetupColumn("");
            ImGui::TableHeadersRow();
            for (const CrewRow& row : rows) {
                const CrewStatus* st = row.status_idx >= 0 ? &status_peers[static_cast<std::size_t>(row.status_idx)].status : nullptr;
                const CrewBuffPeer* bp = row.buffs_idx >= 0 ? &buff_peers[static_cast<std::size_t>(row.buffs_idx)] : nullptr;
                const DriveObserveFile* drive =
                    row.drive_idx >= 0 ? &crew_entries_[static_cast<std::size_t>(row.drive_idx)] : nullptr;
                if (crew_expanded_key_ == row.key) {
                    expanded_status = st;
                    expanded_buffs = bp;
                    expanded_name = row.name;
                }
                const bool is_current = conn_ && crew_ci_equals(row.name, conn_->character_name());
                const bool is_parked = parked_conn_ && crew_ci_equals(row.name, parked_conn_->character_name());
                const bool have_status = st != nullptr && st->valid;
                const bool same_zone = have_status && have_place && st->zone_id == conn_->zone_id() &&
                                       st->zone_instance == conn_->zone_instance();
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                // The name is the focus control: an invisible button over the drawn name queues the same
                // /crew <name> a typed line takes (crew_command); the parked character's row releases.
                const std::string shown =
                    have_status && st->invisible ? "(" + row.name + ")" : row.name;
                const bool focusable = is_parked || (drive != nullptr && !is_current);
                const ImU32 name_color = have_status && st->dead  ? IM_COL32(240, 90, 80, 255)
                                         : have_status && !same_zone && !is_current ? IM_COL32(115, 133, 148, 255)
                                                                                    : IM_COL32(217, 232, 240, 255);
                const ImVec2 name_pos = ImGui::GetCursorScreenPos();
                ImGui::GetWindowDrawList()->AddText(name_pos, name_color, shown.c_str());
                const float name_w = std::max(1.0f, ImGui::CalcTextSize(shown.c_str()).x);
                if (focusable) {
                    if (ImGui::InvisibleButton(("##CrewFocus" + row.key).c_str(),
                                               ImVec2(name_w, ImGui::GetTextLineHeight()))) {
                        if (is_parked) release_clicked = true;
                        else focus_name = row.name;
                    }
                    if (ImGui::IsItemHovered()) {
                        const std::string cls = have_status ? game::class_short_name(st->class_id) : "";
                        const std::string zone = have_status ? st->zone : "";
                        const std::string what =
                            is_parked ? "release back to" : drive && drive->control ? "take control of" : "view";
                        ImGui::SetTooltip("Click to %s %s%s%s%s%s", what.c_str(), row.name.c_str(),
                                          cls.empty() ? "" : " | ", cls.c_str(), zone.empty() ? "" : " | ",
                                          zone.c_str());
                    }
                } else {
                    ImGui::Dummy(ImVec2(name_w, ImGui::GetTextLineHeight()));
                }
                ImGui::TableNextColumn();
                if (!have_status) ImGui::TextUnformatted("--");
                else if (st->dead) ImGui::TextColored(ImVec4(0.95f, 0.30f, 0.25f, 1.0f), "DEAD");
                else crew_pct_text(crew_pct(st->hp, st->max_hp));
                ImGui::TableNextColumn();
                if (!have_status) ImGui::TextUnformatted("--");
                else crew_pct_text(crew_pct(st->mana, st->max_mana));
                ImGui::TableNextColumn();
                if (!have_status) ImGui::TextUnformatted("--");
                else crew_pct_text(crew_pct(st->endurance, st->max_endurance));
                ImGui::TableNextColumn();
                if (is_current || !same_zone) ImGui::TextDisabled("--");
                else ImGui::Text("%.0f", static_cast<double>(glm::distance(my_pos, glm::vec3(st->x, st->y, st->z))));
                ImGui::TableNextColumn();
                if (have_status) ImGui::TextUnformatted(st->zone.c_str());
                else if (drive != nullptr)
                    ImGui::TextUnformatted(drive->profile.empty() ? "(no profile)" : drive->profile.c_str());
                else ImGui::TextUnformatted("--");
                ImGui::TableNextColumn();
                if (bp == nullptr) {
                    ImGui::TextDisabled("--");
                } else {
                    std::size_t detrimental = 0;
                    for (const CrewBuff& b : bp->buffs) detrimental += b.detrimental ? 1u : 0u;
                    const bool expanded = crew_expanded_key_ == row.key;
                    if (ImGui::SmallButton(std::format("{} {}##CrewBuffs{}", expanded ? "-" : "+", bp->buffs.size(),
                                                     row.key)
                                               .c_str()))
                        crew_expanded_key_ = expanded ? std::string() : row.key;
                    if (ImGui::IsItemHovered()) {
                        std::string tip;
                        for (const CrewBuff& b : bp->buffs)
                            tip += std::format("{}{} - {}\n", b.detrimental ? "! " : "", b.name, crew_buff_left(b.tics));
                        if (tip.empty()) tip = "No buffs";
                        else tip.pop_back();
                        ImGui::SetTooltip("%s", tip.c_str());
                    }
                    if (detrimental > 0) {
                        ImGui::SameLine();
                        ImGui::TextColored(ImVec4(0.95f, 0.30f, 0.25f, 1.0f), "(%zu detr.)", detrimental);
                    }
                }
                ImGui::TableNextColumn();
                if (drive != nullptr && row.drive_idx >= 0) {
                    const std::string suffix = "##Crew" + std::to_string(row.drive_idx);
                    if (drive->control) {
                        if (ImGui::SmallButton(("Control" + suffix).c_str())) action_entry = row.drive_idx;
                        ImGui::SameLine();
                        if (ImGui::SmallButton(("New window" + suffix).c_str())) spawn_entry = row.drive_idx;
                        if (ImGui::IsItemHovered())
                            ImGui::SetTooltip("Control it in its own window; this window's character keeps playing");
                    } else {
                        if (ImGui::SmallButton(("View" + suffix).c_str())) {
                            action_entry = row.drive_idx;
                            action_interact = false;
                        }
                        if (drive->interactive) {
                            ImGui::SameLine();
                            if (ImGui::SmallButton(("Interact" + suffix).c_str())) {
                                action_entry = row.drive_idx;
                                action_interact = true;
                            }
                        }
                    }
                }
            }
            ImGui::EndTable();
        }
        ImGui::PopStyleVar();

        // The expanded character's buff matrix under the peer table, with the rest of its status the
        // peer row has no room for. Detrimentals read red, a buff under five minutes reads yellow.
        if (!expanded_name.empty() && expanded_buffs != nullptr) {
            ImGui::Separator();
            ImGui::Text("%s: Buffs", expanded_name.c_str());
            if (expanded_status != nullptr && expanded_status->valid) {
                const CrewStatus& st = *expanded_status;
                if (st.casting_spell != 0) ImGui::Text("Casting %s", st.casting_name.c_str());
                if (!st.target_name.empty()) ImGui::Text("Target: %s", st.target_name.c_str());
                if (st.nav_stuck) ImGui::TextColored(ImVec4(0.95f, 0.30f, 0.25f, 1.0f), "Navigation stuck");
                else if (st.nav_active)
                    ImGui::Text("Walking to %s", st.nav_goal.empty() ? "its goal" : st.nav_goal.c_str());
                if (st.pet_id != 0)
                    ImGui::Text("Pet: %s%s", st.pet_name.c_str(),
                                st.pet_hp_pct >= 0 ? std::format(" ({}% hp)", st.pet_hp_pct).c_str() : "");
                if (st.sitting) ImGui::TextUnformatted("Sitting");
                if (st.in_combat) ImGui::TextUnformatted("In combat");
            }
            auto buff_table = [](const char* id, const std::vector<CrewBuff>& buffs) {
                if (buffs.empty()) return;
                if (!ImGui::BeginTable(id, 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV)) return;
                ImGui::TableSetupColumn("Buff");
                ImGui::TableSetupColumn("Left");
                ImGui::TableSetupColumn("Caster");
                ImGui::TableSetupColumn("Hits");
                ImGui::TableHeadersRow();
                for (const CrewBuff& b : buffs) {
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    const bool song = b.slot >= game::kLongBuffSlots &&
                                      b.slot < game::kLongBuffSlots + game::kShortBuffSlots;
                    const bool discipline = b.slot >= game::kLongBuffSlots + game::kShortBuffSlots;
                    if (b.detrimental) ImGui::TextColored(ImVec4(0.95f, 0.30f, 0.25f, 1.0f), "%s", b.name.c_str());
                    else ImGui::TextUnformatted(b.name.c_str());
                    if (song) {
                        ImGui::SameLine();
                        ImGui::TextDisabled("(song)");
                    } else if (discipline) {
                        ImGui::SameLine();
                        ImGui::TextDisabled("(disc.)");
                    }
                    ImGui::TableNextColumn();
                    if (crew_buff_expiring(b.tics))
                        ImGui::TextColored(ImVec4(0.95f, 0.80f, 0.25f, 1.0f), "%s", crew_buff_left(b.tics).c_str());
                    else ImGui::TextUnformatted(crew_buff_left(b.tics).c_str());
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted(b.caster.c_str());
                    ImGui::TableNextColumn();
                    if (b.hits > 0) ImGui::Text("%u", b.hits);
                    else ImGui::TextUnformatted("-");
                }
                ImGui::EndTable();
            };
            if (expanded_buffs->buffs.empty() && expanded_buffs->pet_buffs.empty())
                ImGui::TextUnformatted("No buffs");
            buff_table("##CrewBuffRows", expanded_buffs->buffs);
            if (!expanded_buffs->pet_buffs.empty()) {
                ImGui::TextUnformatted("Pet buffs");
                buff_table("##CrewPetBuffRows", expanded_buffs->pet_buffs);
            }
        }
        ImGui::Separator();
        ImGui::TextUnformatted("A member that's down comes back with /crew launch <name>.");
    }
    ImGui::End();

    if (release_clicked) {
        if (viewing_control_ && drive_mode_) {
            release_drive_lease();
            quit_ = true;
        } else if (viewing_observe_ || viewing_control_) {
            release_observe();
        }
    } else if (!focus_name.empty()) {
        crew_command(focus_name);
    } else if (action_entry >= 0) {
        const std::size_t i = static_cast<std::size_t>(action_entry);
        if (i < crew_entries_.size() && i < crew_entry_paths_.size()) {
            if (crew_entries_[i].control) switch_to_control(crew_entry_paths_[i]);
            else switch_to_observe(crew_entry_paths_[i], action_interact);
        }
    }
    if (spawn_entry >= 0) spawn_control_window(static_cast<std::size_t>(spawn_entry));
}

} // namespace hailstone::app::client_internal
