#include "AppHdr.h"

#ifdef USE_TILE_LOCAL
#ifdef USE_SDL

#include "windowmanager-sdl.h"

#include "sound.h"      // Needs to be here because WINMM_PLAY_SOUNDS is used below

#ifdef __ANDROID__
# include <SDL.h>
# include <SDL_image.h>
# include <android/log.h>
# include <jni.h>
# include <SDL_mixer.h>
#else
# ifdef TARGET_COMPILER_VC
#  include <SDL.h>
# else
#  include <SDL2/SDL.h>
# endif
# include <SDL_image.h>
# if defined(USE_SOUND) && !defined(WINMM_PLAY_SOUNDS)
#  include <SDL2/SDL_mixer.h>
# endif
#endif

#include "cio.h"
#include "command.h"
#include "database.h"
#include "files.h"
#include "gamepad.h"
#include "gamepad-menu.h"
#include "glwrapper.h"
#include "libutil.h"
#include "macro.h"
#include "options.h"
#include "state.h"
#include "stringutil.h"
#include "syscalls.h"
#include "ui.h"
#include "unicode.h"
#include "version.h"
#include "windowmanager.h"

WindowManager *wm = nullptr;

#define MIN_SDL_WINDOW_SIZE_X 800
#define MIN_SDL_WINDOW_SIZE_Y 480

void WindowManager::create()
{
    if (wm)
        return;

    wm = new SDLWrapper();
#if defined(USE_SOUND) && !defined(WINMM_PLAY_SOUNDS)
    Mix_Init(MIX_INIT_OGG | MIX_INIT_MP3);
    Mix_OpenAudio(MIX_DEFAULT_FREQUENCY, MIX_DEFAULT_FORMAT, 2, 4096);
#endif
}

void WindowManager::shutdown()
{
    delete wm;
    wm = nullptr;
#if defined(USE_SOUND) && !defined(WINMM_PLAY_SOUNDS)
    Mix_CloseAudio();
    while (Mix_Init(0))
        Mix_Quit();
#endif
}

static unsigned char _kmod_to_mod(int modifier)
{
    unsigned char mod = 0;
#ifdef TARGET_OS_WINDOWS
    // AltGr looks like right alt + left ctrl on Windows. Don't treat it as
    // a modifier at all.
    // TODO: linux?
    if (testbits(modifier, KMOD_RALT | KMOD_LCTRL))
        return 0;
#endif

    if (modifier & KMOD_SHIFT)
        mod |= TILES_MOD_SHIFT;
    if (modifier & KMOD_CTRL)
        mod |= TILES_MOD_CTRL;
    if (modifier & KMOD_LALT)
        mod |= TILES_MOD_ALT;
    if (modifier & KMOD_GUI)
        mod |= TILES_MOD_CMD;
    return mod;
}

static unsigned char _get_modifiers(SDL_Keysym &keysym)
{
    // if keysym *is* a modifier key, return that
    switch (keysym.sym)
    {
    case SDLK_LSHIFT:
    case SDLK_RSHIFT:
        return TILES_MOD_SHIFT;
        break;
    case SDLK_LCTRL:
    case SDLK_RCTRL:
        return TILES_MOD_CTRL;
        break;
    case SDLK_LALT:
    case SDLK_RALT:
        return TILES_MOD_ALT;
        break;
    case SDLK_LGUI:
    case SDLK_RGUI:
        return TILES_MOD_CMD;
    default:
        // otherwise, return a mask
        return _kmod_to_mod(keysym.mod);
    }
}

static void _translate_window_event(const SDL_WindowEvent &sdl_event,
                                    wm_event &tile_event)
{
    switch (sdl_event.event)
    {
        case SDL_WINDOWEVENT_SHOWN:
            tile_event.type = WME_ACTIVEEVENT;
            tile_event.active.gain = 1;
            break;
        case SDL_WINDOWEVENT_HIDDEN:
            tile_event.type = WME_ACTIVEEVENT;
            tile_event.active.gain = 0;
            break;
        case SDL_WINDOWEVENT_EXPOSED:
            tile_event.type = WME_EXPOSE;
            break;
        case SDL_WINDOWEVENT_SIZE_CHANGED:
            tile_event.type = WME_RESIZE;
            tile_event.resize.w = sdl_event.data1;
            tile_event.resize.h = sdl_event.data2;
            break;
        case SDL_WINDOWEVENT_MOVED:
            tile_event.type = WME_MOVE;
            break;
        default:
            tile_event.type = WME_NOEVENT;
            break;
    }
}

static int _apply_alt(int key, int mod)
{
    // TODO: alt handling remains fairly broken
#ifdef TARGET_OS_MACOSX
    // mac: there's also a textinput event, suppress the keysym handling.
    // TODO: something better?
    if ((mod == TILES_MOD_ALT) && key >= 0 && key < 128)
        return 0;
#endif
    // don't mess with SDL internal special keycodes
    if (key > 0 && !!(key & (1<<30)))
        return key;
    // TODO: does this work on windows / linux?
    if ((mod & TILES_MOD_ALT) && key > CK_NO_KEY)
        key = key + CK_ALT_BASE;

    if ((mod & TILES_MOD_CMD) && key > CK_NO_KEY)
        key += CK_CMD_BASE;
    return key;
}

static int _apply_ctrlshift(int key, int mod)
{
    if (!(mod & (TILES_MOD_SHIFT | TILES_MOD_CTRL)))
        return key;
    const bool shift = bool(mod & TILES_MOD_SHIFT);
    const bool ctrl = bool(mod & TILES_MOD_CTRL);

    const int nav_key_offset =
          shift && ctrl ? CK_CTRL_SHIFT_UP - CK_UP
        : ctrl          ? CK_CTRL_UP - CK_UP
        : shift         ? CK_SHIFT_UP - CK_UP
        : 0;

    const int extra_nav_key_offset =
          shift && ctrl ? CK_CTRL_SHIFT_ENTER - CK_ENTER_PLACEHOLDER
        : ctrl          ? CK_CTRL_ENTER - CK_ENTER_PLACEHOLDER
        : shift         ? CK_SHIFT_ENTER - CK_ENTER_PLACEHOLDER
        : 0;

    // internal keycodes for various modified special keys. We handle ones that
    // have ascii codes case-by-case, and then handle regular navigation keys
    // more generally. All of these have ctrl, shift, and ctrl-shift variants.
    // TODO: alt?
    if (key == CK_TAB)
        return CK_TAB_PLACEHOLDER + nav_key_offset;
    else if (key == CK_ENTER)
        return CK_ENTER_PLACEHOLDER + extra_nav_key_offset;
    else if (key == CK_BKSP)
        return CK_BKSP_PLACEHOLDER + extra_nav_key_offset;
    else if (key == CK_ESCAPE)
        return CK_ESCAPE_PLACEHOLDER + extra_nav_key_offset;
    else if (key == CK_DELETE)
        return CK_DELETE_PLACEHOLDER + extra_nav_key_offset;
    else if (key == ' ')
        return CK_SPACE_PLACEHOLDER + extra_nav_key_offset;
    else if (key >= CK_UP && key <= CK_TAB_PLACEHOLDER)
        return key + nav_key_offset;

    if (key >= CK_MIN_NUMPAD && key <= CK_MAX_NUMPAD)
    {
        // special case handling of enter, we don't have modified variants
        // of the numpad key, so fall back on regular enter. (unmodified case
        // already returned.)
        if (key == CK_NUMPAD_ENTER)
            return CK_ENTER_PLACEHOLDER + extra_nav_key_offset;

        // hacky: for modified numpad numbers, turn them into the
        // corresponding nav key. (E.g. shift+9 turns into shift+pgup.) This
        // is basically because we need a way for modified move commands to
        // work.
        // XX previous versions mapped even unmodified numpad keys on
        // tiles to their nav equivalents, would this be better?
        return _apply_ctrlshift(numpad_to_regular(key, true), mod);
    }

    // TILES_SDL extended ctrl keys
    // doing this for anything less than `a` is pretty bizarre, but it has
    // worked this way for some time without producing any issues it seems.
    // Most of the bizarre keycodes this produces on a US keyboard are negative
    // and don't conflict with any internal keycodes.
    // TODO: previously this was also applied to 1<<30 keycodes...
    if (key >= SDLK_EXCLAIM && key < 128 && ctrl)
        return LC_CONTROL(key);

    return key;
}

static int _apply_modifiers(int key, int mod)
{
    // overall fairly weird. The goal is to turn key-modifier combos into
    // distinct keycodes where appropriate. Keycodes were a mistake, tell your
    // friends
    //
    // Alt: handled by systematically shifting keycodes by -3000. This means
    // that all Alt keycodes are negative, in an otherwise unused range between
    // around -4500 and -3256. Does not apply to synthetic mouse keycodes, or
    // to SDL-internal keycodes that have the 1<<30 bit set.
    //
    // Ctrl: For various special keys, use crawl-internal keycodes that are
    // defined similarly to how the special keys' base keycodes are defined
    // (generally between -200 and -1500). For ascii keys (for SDL we go down
    // much lower than is normally done for this...) use the regular ascii
    // ctrl mapping scheme (aka keycode - 'a'). For anything else, currently
    // no ctrl scheme defined.
    //
    // Shift: For various special keys, use crawl-internal keycodes as for
    // ctrl. There are also explicit ctrl-shift variants defined. For ascii,
    // shift does what you'd expect based on the keyboard. Otherwise, no impact
    // of shift modifier.
    //
    // Command (mac): handled like Alt, but with a shift of -20000. This leaves
    // room for the alt shift + everything else.
    return _apply_alt(_apply_ctrlshift(key, mod), mod);
}

static int _translate_keysym(SDL_Keysym &keysym)
{
    // This function returns the key that was hit. Returning zero implies that
    // the keypress (e.g. hitting shift on its own) should be eaten and not
    // handled, or that it is an unmodified ascii(ish) key.

#ifdef TARGET_OS_WINDOWS
    // AltGr looks like right alt + left ctrl on Windows. Let the input
    // method generate a TextInput event rather than trying to handle it
    // as a KeyDown.
    if (testbits(keysym.mod, KMOD_RALT | KMOD_LCTRL))
        return 0;
#endif

    switch (keysym.sym)
    {
    case SDLK_LSHIFT:
    case SDLK_RSHIFT:
    case SDLK_LCTRL:
    case SDLK_RCTRL:
    case SDLK_LALT:
    case SDLK_RALT:
    case SDLK_LGUI: // mac command keys
    case SDLK_RGUI:
    case SDLK_NUMLOCKCLEAR: // may sometimes be clear, but sometimes numlock
    case SDLK_CAPSLOCK:
    case SDLK_SCROLLLOCK:
    case SDLK_MODE:
        // Don't handle these.
        return 0;
    default:
        break;
    }

    const int mod = _get_modifiers(keysym);

    //int offset = mod ? 1000 + 256 * mod : 0;

    // check for various direct mappings for the base keysym
    int mapped = 0;
    switch (keysym.sym)
    {
    case SDLK_KP_ENTER:   mapped = CK_NUMPAD_ENTER; break;
    case SDLK_RETURN:     mapped = CK_ENTER; break;
    case SDLK_BACKSPACE:  mapped = CK_BKSP; break;
    case SDLK_AC_BACK:
    case SDLK_ESCAPE:     mapped = CK_ESCAPE; break;
    case SDLK_KP_PERIOD:
    case SDLK_KP_DECIMAL: mapped = CK_NUMPAD_DECIMAL; break;
    case SDLK_DELETE:     mapped = CK_DELETE; break;


    case SDLK_F1:
    case SDLK_F2:
    case SDLK_F3:
    case SDLK_F4:
    case SDLK_F5:
    case SDLK_F6:
    case SDLK_F7:
    case SDLK_F8:
    case SDLK_F9:
    case SDLK_F10:
    case SDLK_F11:
    case SDLK_F12:
    case SDLK_F13:
    case SDLK_F14:
    case SDLK_F15:
        // F-keys are negative keysyms, so invert
        // XX ctrl + F-keys?
        mapped = CK_F1 - (keysym.sym - SDLK_F1);
        break;

    // TODO: previous versions did something wacky here for SDLK_HELP,
    // SDLK_PRINTSCREEN, SDLK_SYSREQ, SDLK_PAUSE, SDLK_MENU, SDLK_POWER,
    // SDLK_UNDO. These are still allowed but cannot receive modifiers. Do
    // players actually want ctrl-menu etc?

    // everything below here translates unmodified versions into crawl-internal
    // keycodes, see cio.h

    // TODO: previous versions of this mapped keypad 5 to CLEAR for some reason..
    case SDLK_KP_0:        mapped = CK_NUMPAD_0; break;
    case SDLK_KP_1:        mapped = CK_NUMPAD_1; break;
    case SDLK_KP_2:        mapped = CK_NUMPAD_2; break;
    case SDLK_KP_3:        mapped = CK_NUMPAD_3; break;
    case SDLK_KP_4:        mapped = CK_NUMPAD_4; break;
    case SDLK_KP_5:        mapped = CK_NUMPAD_5; break;
    case SDLK_KP_6:        mapped = CK_NUMPAD_6; break;
    case SDLK_KP_7:        mapped = CK_NUMPAD_7; break;
    case SDLK_KP_8:        mapped = CK_NUMPAD_8; break;
    case SDLK_KP_9:        mapped = CK_NUMPAD_9; break;
    case SDLK_UP:          mapped = CK_UP; break;
    case SDLK_DOWN:        mapped = CK_DOWN; break;
    case SDLK_LEFT:        mapped = CK_LEFT; break;
    case SDLK_RIGHT:       mapped = CK_RIGHT; break;
    case SDLK_INSERT:      mapped = CK_INSERT; break;
    case SDLK_HOME:        mapped = CK_HOME; break;
    case SDLK_END:         mapped = CK_END; break;
    case SDLK_CLEAR:       mapped = CK_CLEAR; break;
    case SDLK_PAGEUP:      mapped = CK_PGUP; break;
    case SDLK_PAGEDOWN:    mapped = CK_PGDN; break;
    case SDLK_TAB:         mapped = CK_TAB; break;
    case SDLK_KP_PLUS:     mapped = CK_NUMPAD_ADD; break;
    case SDLK_KP_MINUS:    mapped = CK_NUMPAD_SUBTRACT; break;
    case SDLK_KP_MULTIPLY: mapped = CK_NUMPAD_MULTIPLY; break;
    case SDLK_KP_DIVIDE:   mapped = CK_NUMPAD_DIVIDE; break;
    case SDLK_KP_EQUALS:   mapped = CK_NUMPAD_EQUALS; break;
    default:
        break;
    }
    if (mapped != 0)
        return _apply_modifiers(mapped, mod);

    // don't set a keysym for anything without a modifier key past here
    // TODO: pass 1<<30 SDL keycodes that are left back as keycodes?
    if (!(mod & (TILES_MOD_CTRL | TILES_MOD_ALT | TILES_MOD_CMD)))
        return 0;

    // mostly regular ascii, and SDL weird stuff left.
    return _apply_modifiers(keysym.sym, mod);
}

static void _translate_event(const SDL_MouseMotionEvent &sdl_event,
                             wm_mouse_event &tile_event)
{
    tile_event.held   = wm_mouse_event::NONE;
    tile_event.event  = wm_mouse_event::MOVE;
    tile_event.button = wm_mouse_event::NONE;
    tile_event.px     = display_density.apply_game_scale(sdl_event.x);
    tile_event.py     = display_density.apply_game_scale(sdl_event.y);
    tile_event.held   = wm->get_mouse_state(nullptr, nullptr);
    tile_event.mod    = wm->get_mod_state();

    // TODO: enne - do we want the relative motion?
}

static void _translate_event(const SDL_MouseButtonEvent &sdl_event,
                             wm_mouse_event &tile_event)
{
    tile_event.held  = wm_mouse_event::NONE;
    tile_event.event = (sdl_event.type == SDL_MOUSEBUTTONDOWN) ?
    wm_mouse_event::PRESS : wm_mouse_event::RELEASE;
    switch (sdl_event.button)
    {
    case SDL_BUTTON_LEFT:
        tile_event.button = wm_mouse_event::LEFT;
        break;
    case SDL_BUTTON_RIGHT:
        tile_event.button = wm_mouse_event::RIGHT;
        break;
    case SDL_BUTTON_MIDDLE:
        tile_event.button = wm_mouse_event::MIDDLE;
        break;
    default:
        // Unhandled button.
        tile_event.button = wm_mouse_event::NONE;
        break;
    }
    tile_event.px = display_density.apply_game_scale(sdl_event.x);
    tile_event.py = display_density.apply_game_scale(sdl_event.y);
    tile_event.held = wm->get_mouse_state(nullptr, nullptr);
    tile_event.mod = wm->get_mod_state();
}

static void _translate_wheel_event(const SDL_MouseWheelEvent &sdl_event,
                                   wm_mouse_event &tile_event)
{
    tile_event.held  = wm_mouse_event::NONE;
    tile_event.event = wm_mouse_event::WHEEL;
    tile_event.button = (sdl_event.y < 0) ? wm_mouse_event::SCROLL_DOWN
                                          : wm_mouse_event::SCROLL_UP;
    tile_event.px = display_density.apply_game_scale(sdl_event.x);
    tile_event.py = display_density.apply_game_scale(sdl_event.y);
}

/////////////////////////////////////////////////////////////////////////////
// ゲームパッド(ja-tools/GAMEPAD_DESIGN.md)
//
// パッドの出来事は gamepad_state(gamepad.cc)で方向と押しに直し、
// wait_event() がキー 1 つの WME_KEYDOWN として返す。ゲーム側は何も知らない。

// 検査用の台本(CRAWL_PAD_TEST)が流す偽の出来事の機器番号。実機と同じ道を通す。
static const int PAD_INJECTED_ID = -2;

static FILE *_pad_log = nullptr; // CRAWL_PAD_LOG(出したキーの記録)

// ゲームがメイン画面でコマンドを待っているか。このときだけコマンドを出す
// (GAMEPAD_DESIGN.md §2.1)。
static bool _pad_in_command_context()
{
    return crawl_state.waiting_for_command
           && mouse_control::current_mode() == MOUSE_MODE_COMMAND
           && !ui::has_layout();
}

// メニュー・ポップアップの中か。狙いと階の地図も UI の層だが、そこでは斜めに
// カーソルを動かせるのでメニューには数えない。
static bool _pad_in_menu()
{
    if (!ui::has_layout())
        return false;
    const KeymapContext km = ui::current_keymap();
    return km != KMC_TARGETING && km != KMC_LEVELMAP;
}

// 場面(GAMEPAD_DESIGN.md §2.4)。コマンド待ちでないときの、ボタンの固定の役目を決める。
enum class pad_scene
{
    command,    // コマンド待ち(割り当てたコマンドを出す)
    targeting,  // 狙い・見回す
    levelmap,   // 階の地図
    menu,       // メニュー・ポップアップ
    other,      // メッセージ欄の問い・-more- など
};

static pad_scene _pad_scene()
{
    if (_pad_in_command_context())
        return pad_scene::command;
    if (ui::has_layout())
    {
        const KeymapContext km = ui::current_keymap();
        if (km == KMC_TARGETING)
            return pad_scene::targeting;
        if (km == KMC_LEVELMAP)
            return pad_scene::levelmap;
        return pad_scene::menu;
    }
    switch (mouse_control::current_mode())
    {
    case MOUSE_MODE_TARGET:
    case MOUSE_MODE_TARGET_DIR:
    case MOUSE_MODE_TARGET_PATH:
        return pad_scene::targeting;
    default:
        return pad_scene::other;
    }
}

// 場面ごとの、単独押しのボタンの固定の役目(キーボードのキーを出す)。無ければ 0。
static int _pad_scene_key(pad_scene scene, pad_button b)
{
    switch (scene)
    {
    case pad_scene::targeting:
        switch (b)
        {
        case PAD_LB: return '-';    // 前の相手
        case PAD_RB: return '+';    // 次の相手
        case PAD_X:  return 'v';    // 説明を見る
        case PAD_Y:  return '!';    // 届かなくても撃つ
        case PAD_RT: return CK_ENTER; // 撃つ(RT を 2 回で射撃)
        default:     return 0;
        }
    case pad_scene::levelmap:
        switch (b)
        {
        case PAD_LB: return '>';    // 下り階段を探す
        case PAD_RB: return '<';    // 上り階段を探す
        case PAD_LT: return '[';    // 前の階
        case PAD_RT: return ']';    // 次の階
        case PAD_X:  return '@';    // 自分の位置へ
        default:     return 0;
        }
    case pad_scene::menu:
        switch (b)
        {
        case PAD_X:  return CK_PAD_SELECT; // 選択の切り替え(個数のある品物は個数を訊く)
        case PAD_Y:  return ',';    // 全部選ぶ
        case PAD_LB: return CK_PGUP;
        case PAD_RB: return CK_PGDN;
        case PAD_LT: return '!';    // 表示・モードの切り替え(能力・呪文・品物など)
        case PAD_RT: return '?';    // 説明・ヘルプ
        default:     return 0;
        }
    default:
        return 0;
    }
}

#ifdef __ANDROID__
// バーチャルパッドのボタンに出す役目の名前(GAMEPAD_DESIGN.md §9.5)。
// _pad_output_to_key と同じ順で決める。何も起きないボタンは空。
static string _pad_label(pad_scene scene, pad_button b, int mods)
{
    if (gamepad_menu_capturing() || !pad_slot_valid(b, mods))
        return "";
    if (mods == 0)
    {
        switch (b)
        {
        case PAD_L3: return tagged_jtrans("[pad label]", "Click");
        case PAD_R3: return tagged_jtrans("[pad label]", "Right-click");
        case PAD_A:
            return scene == pad_scene::command
                   ? "" : tagged_jtrans("[pad label]", "Confirm");
        case PAD_B:
            return scene == pad_scene::command
                   ? "" : tagged_jtrans("[pad label]", "Cancel");
        default:
            break;
        }
        if (text_input_active())
        {
            if (b == PAD_Y)
                return tagged_jtrans("[pad label]", "Pick a character");
            if (b == PAD_X)
                return tagged_jtrans("[pad label]", "Delete a character");
        }
        if (scene != pad_scene::command)
        {
            const char *what = nullptr;
            switch (_pad_scene_key(scene, b))
            {
            case '-':           what = "Previous target"; break;
            case '+':           what = "Next target"; break;
            case 'v':           what = "Describe"; break;
            case '!':           what = scene == pad_scene::targeting
                                       ? "Fire anyway" : "Switch view"; break;
            case CK_ENTER:      what = "Fire"; break;
            case '>':           what = "Find downstairs"; break;
            case '<':           what = "Find upstairs"; break;
            case '[':           what = "Previous level"; break;
            case ']':           what = "Next level"; break;
            case '@':           what = "Go to yourself"; break;
            case CK_PAD_SELECT: what = "Select"; break;
            case ',':           what = "Select all"; break;
            case CK_PGUP:       what = "Previous page"; break;
            case CK_PGDN:       what = "Next page"; break;
            case '?':           what = "Help"; break;
            default:            break;
            }
            if (what)
                return tagged_jtrans("[pad label]", what);
        }
    }
    // 割り当てたコマンドはコマンド待ちのときだけ出る
    if (scene != pad_scene::command)
        return "";
    const command_type cmd = gamepad_bound_command(b, mods);
    return cmd == CMD_NO_CMD ? "" : gamepad_command_short_name(cmd);
}

// 握った LB・RB で方向の役目が変わるとき(§4.3)の、左スティックの名前。
static string _pad_stick_label(pad_scene scene, int mods)
{
    if (!mods || gamepad_menu_capturing())
        return "";
    if (scene == pad_scene::command)
    {
        return tagged_jtrans("[pad label]",
                             mods & PAD_MOD_LB ? "Run" : "Attack in place");
    }
    if (scene == pad_scene::levelmap)
        return tagged_jtrans("[pad label]", "Jump 10 squares");
    return "";
}

// バーチャルパッドの並び(DCSSVirtualPad の A B X Y RB RT LB LT Start Back
// 左スティック R3 L3 右スティック)で、4 つの層をまとめた文。変わったときだけ渡す。
static void _pad_send_labels()
{
    static string last;
    static uint32_t last_at = 0;
    static int last_state = -1;
    // 場面が変わったときと、割り当ての変更を拾うために 1 秒ごとに作り直す
    const pad_scene scene = _pad_scene();
    const int state = static_cast<int>(scene) * 4
                      + (text_input_active() ? 1 : 0)
                      + (gamepad_menu_capturing() ? 2 : 0);
    const uint32_t now = SDL_GetTicks();
    if (state == last_state && now - last_at < 1000)
        return;
    last_state = state;
    last_at = now;

    static const int order[] =
    {
        PAD_A, PAD_B, PAD_X, PAD_Y, PAD_RB, PAD_RT, PAD_LB, PAD_LT,
        PAD_START, PAD_BACK, -1, PAD_R3, PAD_L3, -2,
    };
    string labels;
    for (int mods = 0; mods < NUM_PAD_LAYERS; ++mods)
    {
        if (mods)
            labels += '\n';
        bool first = true;
        for (int b : order)
        {
            if (!first)
                labels += '\t';
            first = false;
            string label = b == -1 ? _pad_stick_label(scene, mods)
                         : b == -2 ? ""
                         : _pad_label(scene, static_cast<pad_button>(b), mods);
            // 区切りの文字を名前に入れない
            for (char &ch : label)
                if (ch == '\t' || ch == '\n')
                    ch = ' ';
            labels += label;
        }
    }
    if (labels == last)
        return;
    last = labels;
    jni_pad_labels(labels);
}
#endif

static int _pad_direction_key(int dx, int dy)
{
    // メニューの中では斜めの Home/PgUp などが「先頭へ」「1 ページ」になって
    // しまうので、縦の成分だけを出す(メニューは縦に並ぶ)。
    if (dx != 0 && dy != 0 && _pad_in_menu())
        dx = 0;
    // 矢印キーとテンキー(NumLock 無し)と同じキー。
    static const int keys[3][3] =
    {
        { CK_HOME, CK_UP,   CK_PGUP  },
        { CK_LEFT, 0,       CK_RIGHT },
        { CK_END,  CK_DOWN, CK_PGDN  },
    };
    return keys[dy + 1][dx + 1];
}

static int _pad_output_to_key(const pad_output &out)
{
    if (out.is_direction)
    {
        const int key = _pad_direction_key(out.dx, out.dy);
        // LB・RB を握ったままの方向は Shift・Ctrl+方向(GAMEPAD_DESIGN.md §4.3)。
        // ゲームでは走る・その場で攻撃、狙いでは一直線に撃つ、地図では 10 マス跳ぶ。
        // キーコードは矢印から PgDn まで、Shift・Ctrl の順に同じ並びで続く(cio.h)。
        if (key && out.mods & PAD_MOD_LB)
            return key + (CK_SHIFT_UP - CK_UP);
        if (key && out.mods & PAD_MOD_RB)
            return key + (CK_CTRL_UP - CK_UP);
        return key;
    }

    // 単独押しの A と B は決定・取消で固定(同時押しの層の A・B は枠)。
    // 単独押しの L3・R3(クリック)は pad_click() が先に取る。
    if (out.mods == 0 && (out.button == PAD_A || out.button == PAD_B))
    {
        // コマンド待ちの画面で Enter/Esc を出すと「そのコマンドは存在しません」が
        // 出るだけなので何もしない(B で自動探索を止めたあとなど)。
        if (_pad_in_command_context())
            return CK_NO_KEY;
        return out.button == PAD_A ? CK_ENTER : CK_ESCAPE;
    }

    // 文字の入力欄を使っている間は、Y で文字を選ぶメニュー、X で 1 文字消す
    // (パッドでは文字のキーを押せない。GAMEPAD_DESIGN.md §10)。
    if (out.mods == 0 && text_input_active())
    {
        if (out.button == PAD_Y)
            return CK_PAD_TEXT_PICK;
        if (out.button == PAD_X)
            return CK_BKSP;
    }

    // 割り当ての画面が開いている間は、押したボタンの枠を開くために枠のキーを出す。
    if (gamepad_menu_capturing())
        return CK_PAD_BASE - pad_slot(out.button, out.mods);

    // コマンド待ちでない場面では、単独押しのボタンに場面ごとの固定の役目がある
    // (狙いの相手の切り替え、地図の階段探し、メニューの選択の切り替えなど)。
    if (out.mods == 0)
    {
        const pad_scene scene = _pad_scene();
        if (scene != pad_scene::command)
        {
            if (const int key = _pad_scene_key(scene, out.button))
                return key;
        }
    }

    const command_type cmd = gamepad_bound_command(out.button, out.mods);
    if (cmd != CMD_NO_CMD)
    {
        // キーマップも bindkey も通らない、マウスのクリックと同じ道。
        // コマンドを待っていない場面では何もしない(CK_NO_KEY は読み捨てられる)。
        return _pad_in_command_context() ? encode_command_as_key(cmd)
                                         : CK_NO_KEY;
    }
    // 割り当ての無い枠は、その枠のキーを出す。マクロ(~ のマクロ編集)や
    // キーマップのトリガーになる。登録が無ければゲームが無視する。
    return CK_PAD_BASE - pad_slot(out.button, out.mods);
}

static void _pad_log_key(const pad_output &out, int key)
{
    if (!_pad_log)
        return;
    string what = out.is_direction
        ? make_stringf("dir %d,%d", out.dx, out.dy)
        : pad_slot_name(out.button, out.mods);
    string result;
    if (key == CK_NO_KEY)
        result = "(none)";
    else if (-key > CMD_NO_CMD && -key < CMD_MAX_CMD)
        result = command_to_name(static_cast<command_type>(-key));
    else
        result = keycode_to_name(key, false);
    fprintf(_pad_log, "%u %s -> %s%s%s\n", SDL_GetTicks(), what.c_str(),
            result.c_str(),
            _pad_in_menu() ? " [menu]" : ui::has_layout() ? " [ui]" : "",
            _pad_in_command_context() ? " [command]" : "");
    fflush(_pad_log);
}

// 検査用の台本(CRAWL_PAD_TEST)。GAMEPAD_DESIGN.md §6。
struct pad_script_step
{
    uint32_t at;     // 台本の始まりからのミリ秒
    SDL_Event event;
};

struct pad_script
{
    vector<pad_script_step> steps;
    size_t next = 0;
};

static pad_script _pad_test_script;

static bool _pad_script_button(const string &name, SDL_Event &ev, bool down)
{
    static const struct { const char *name; SDL_GameControllerButton button; }
    buttons[] =
    {
        { "a", SDL_CONTROLLER_BUTTON_A },
        { "b", SDL_CONTROLLER_BUTTON_B },
        { "x", SDL_CONTROLLER_BUTTON_X },
        { "y", SDL_CONTROLLER_BUTTON_Y },
        { "lb", SDL_CONTROLLER_BUTTON_LEFTSHOULDER },
        { "rb", SDL_CONTROLLER_BUTTON_RIGHTSHOULDER },
        { "back", SDL_CONTROLLER_BUTTON_BACK },
        { "start", SDL_CONTROLLER_BUTTON_START },
        { "l3", SDL_CONTROLLER_BUTTON_LEFTSTICK },
        { "r3", SDL_CONTROLLER_BUTTON_RIGHTSTICK },
        { "up", SDL_CONTROLLER_BUTTON_DPAD_UP },
        { "down", SDL_CONTROLLER_BUTTON_DPAD_DOWN },
        { "left", SDL_CONTROLLER_BUTTON_DPAD_LEFT },
        { "right", SDL_CONTROLLER_BUTTON_DPAD_RIGHT },
    };
    const string lower = lowercase_string(name);
    for (const auto &b : buttons)
    {
        if (lower != b.name)
            continue;
        memset(&ev, 0, sizeof(ev));
        ev.type = down ? SDL_CONTROLLERBUTTONDOWN : SDL_CONTROLLERBUTTONUP;
        ev.cbutton.which = PAD_INJECTED_ID;
        ev.cbutton.button = b.button;
        ev.cbutton.state = down ? SDL_PRESSED : SDL_RELEASED;
        return true;
    }
    // トリガは軸。押す = 32767、離す = 0。
    if (lower == "lt" || lower == "rt")
    {
        memset(&ev, 0, sizeof(ev));
        ev.type = SDL_CONTROLLERAXISMOTION;
        ev.caxis.which = PAD_INJECTED_ID;
        ev.caxis.axis = lower == "lt" ? SDL_CONTROLLER_AXIS_TRIGGERLEFT
                                      : SDL_CONTROLLER_AXIS_TRIGGERRIGHT;
        ev.caxis.value = down ? 32767 : 0;
        return true;
    }
    return false;
}

static void _pad_parse_test_script(const string &text)
{
    uint32_t at = 0;
    for (const string &token : split_string(" ", text))
    {
        SDL_Event ev;
        const size_t eq = token.find('=');
        if (isadigit(token[0]))
            at += atoi(token.c_str());
        else if (eq != string::npos)
        {
            // 軸の値: LX=32000 / LY=-32000 / RX=20000 / LT=20000 / RT=0
            static const struct { const char *name; SDL_GameControllerAxis axis; }
            axes[] =
            {
                { "lx", SDL_CONTROLLER_AXIS_LEFTX },
                { "ly", SDL_CONTROLLER_AXIS_LEFTY },
                { "rx", SDL_CONTROLLER_AXIS_RIGHTX },
                { "ry", SDL_CONTROLLER_AXIS_RIGHTY },
                { "lt", SDL_CONTROLLER_AXIS_TRIGGERLEFT },
                { "rt", SDL_CONTROLLER_AXIS_TRIGGERRIGHT },
            };
            const string name = lowercase_string(token.substr(0, eq));
            for (const auto &a : axes)
            {
                if (name != a.name)
                    continue;
                memset(&ev, 0, sizeof(ev));
                ev.type = SDL_CONTROLLERAXISMOTION;
                ev.caxis.which = PAD_INJECTED_ID;
                ev.caxis.axis = a.axis;
                ev.caxis.value = atoi(token.substr(eq + 1).c_str());
                _pad_test_script.steps.push_back({ at, ev });
            }
        }
        else if (token[0] == '+' || token[0] == '-')
        {
            if (_pad_script_button(token.substr(1), ev, token[0] == '+'))
                _pad_test_script.steps.push_back({ at, ev });
        }
        else if (_pad_script_button(token, ev, true))
        {
            // 名前だけなら、押して 60ms 後に離す。
            _pad_test_script.steps.push_back({ at, ev });
            _pad_script_button(token, ev, false);
            _pad_test_script.steps.push_back({ at + 60, ev });
            at += 60;
        }
    }
}

#ifdef __ANDROID__
// Android の物理のパッドとバーチャルパッド(GAMEPAD_DESIGN.md §9)。Java 側
// (DCSSGamepad・DCSSVirtualPad)がボタンと軸を渡してくるので、検査用の台本と同じく
// 偽のパッドの出来事として積む。SDL 2.0.7 は Android のパッドをほとんど認めないため。
// SDL_PushEvent は別のスレッド(Java の UI スレッド)から呼んでよい。
extern "C" JNIEXPORT void JNICALL
Java_org_libsdl_app_SDLActivity_nativePadButton(JNIEnv *env, jclass cls,
                                                jint button, jboolean down)
{
    UNUSED(env, cls);
    SDL_Event ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = down ? SDL_CONTROLLERBUTTONDOWN : SDL_CONTROLLERBUTTONUP;
    ev.cbutton.which = PAD_INJECTED_ID;
    ev.cbutton.button = static_cast<Uint8>(button);
    ev.cbutton.state = down ? SDL_PRESSED : SDL_RELEASED;
    SDL_PushEvent(&ev);
}

extern "C" JNIEXPORT void JNICALL
Java_org_libsdl_app_SDLActivity_nativePadAxis(JNIEnv *env, jclass cls,
                                              jint axis, jint value)
{
    UNUSED(env, cls);
    SDL_Event ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = SDL_CONTROLLERAXISMOTION;
    ev.caxis.which = PAD_INJECTED_ID;
    ev.caxis.axis = static_cast<Uint8>(axis);
    ev.caxis.value = static_cast<Sint16>(value);
    SDL_PushEvent(&ev);
}
#endif

static unsigned int _pad_script_timer(unsigned int interval, void *param)
{
    UNUSED(interval);
    pad_script &script = *static_cast<pad_script *>(param);
    if (script.next >= script.steps.size())
        return 0;
    const uint32_t now_at = script.steps[script.next].at;
    while (script.next < script.steps.size()
           && script.steps[script.next].at <= now_at)
    {
        SDL_PushEvent(&script.steps[script.next].event);
        ++script.next;
    }
    if (script.next >= script.steps.size())
        return 0;
    return max<uint32_t>(1, script.steps[script.next].at - now_at);
}

void SDLWrapper::pad_open(int device_index)
{
    if (m_pad)
        return; // 1 本だけ持つ(2 本目は無視する)
    if (!SDL_IsGameController(device_index))
        return;
    SDL_GameController *pad = SDL_GameControllerOpen(device_index);
    if (!pad)
        return;
    m_pad = pad;
    m_pad_id = SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(pad));
    // 挿した直後は「握ったまま」を走らせない(約束 2)。
    pad_forget();
    if (_pad_log)
    {
        const char *name = SDL_GameControllerName(pad);
        fprintf(_pad_log, "%u open %s\n", SDL_GetTicks(), name ? name : "?");
        fflush(_pad_log);
    }
}

void SDLWrapper::pad_close()
{
    if (m_pad)
        SDL_GameControllerClose(m_pad);
    m_pad = nullptr;
    m_pad_id = -1;
    pad_forget();
}

void SDLWrapper::pad_forget()
{
    m_pad_state.forget();
    // 握ったままのトリガを、焦点が戻った瞬間に押しと数えない。
    if (m_pad)
    {
        m_pad_state.sync_trigger(0, SDL_GameControllerGetAxis(m_pad,
                                        SDL_CONTROLLER_AXIS_TRIGGERLEFT));
        m_pad_state.sync_trigger(1, SDL_GameControllerGetAxis(m_pad,
                                        SDL_CONTROLLER_AXIS_TRIGGERRIGHT));
    }
}

// パッドの出来事なら状態機械へ流して true。
bool SDLWrapper::pad_handle_event(const SDL_Event &event)
{
    switch (event.type)
    {
    case SDL_CONTROLLERDEVICEADDED:
        pad_open(event.cdevice.which);
        return true;
    case SDL_CONTROLLERDEVICEREMOVED:
        if (event.cdevice.which == m_pad_id)
            pad_close();
        return true;
    case SDL_CONTROLLERDEVICEREMAPPED:
        return true;
    case SDL_CONTROLLERBUTTONDOWN:
    case SDL_CONTROLLERBUTTONUP:
    {
        if (event.cbutton.which != m_pad_id
            && event.cbutton.which != PAD_INJECTED_ID)
        {
            return true; // 開いていない 2 本目のパッド
        }
        const bool down = event.type == SDL_CONTROLLERBUTTONDOWN;
        switch (event.cbutton.button)
        {
        case SDL_CONTROLLER_BUTTON_DPAD_UP:
            m_pad_state.set_dpad(PAD_DPAD_UP, down);
            return true;
        case SDL_CONTROLLER_BUTTON_DPAD_DOWN:
            m_pad_state.set_dpad(PAD_DPAD_DOWN, down);
            return true;
        case SDL_CONTROLLER_BUTTON_DPAD_LEFT:
            m_pad_state.set_dpad(PAD_DPAD_LEFT, down);
            return true;
        case SDL_CONTROLLER_BUTTON_DPAD_RIGHT:
            m_pad_state.set_dpad(PAD_DPAD_RIGHT, down);
            return true;
        case SDL_CONTROLLER_BUTTON_A:
            m_pad_state.set_button(PAD_A, down);
            return true;
        case SDL_CONTROLLER_BUTTON_B:
            m_pad_state.set_button(PAD_B, down);
            return true;
        case SDL_CONTROLLER_BUTTON_X:
            m_pad_state.set_button(PAD_X, down);
            return true;
        case SDL_CONTROLLER_BUTTON_Y:
            m_pad_state.set_button(PAD_Y, down);
            return true;
        case SDL_CONTROLLER_BUTTON_LEFTSHOULDER:
            m_pad_state.set_button(PAD_LB, down);
            return true;
        case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER:
            m_pad_state.set_button(PAD_RB, down);
            return true;
        case SDL_CONTROLLER_BUTTON_BACK:
            m_pad_state.set_button(PAD_BACK, down);
            return true;
        case SDL_CONTROLLER_BUTTON_START:
            m_pad_state.set_button(PAD_START, down);
            return true;
        case SDL_CONTROLLER_BUTTON_LEFTSTICK:
            m_pad_state.set_button(PAD_L3, down);
            return true;
        case SDL_CONTROLLER_BUTTON_RIGHTSTICK:
            m_pad_state.set_button(PAD_R3, down);
            return true;
        default:
            return true; // Guide など知らないボタンは食って捨てる
        }
    }
    case SDL_CONTROLLERAXISMOTION:
        if (event.caxis.which != m_pad_id
            && event.caxis.which != PAD_INJECTED_ID)
        {
            return true;
        }
        switch (event.caxis.axis)
        {
        case SDL_CONTROLLER_AXIS_LEFTX:
            m_pad_state.set_stick(0, event.caxis.value);
            break;
        case SDL_CONTROLLER_AXIS_LEFTY:
            m_pad_state.set_stick(1, event.caxis.value);
            break;
        case SDL_CONTROLLER_AXIS_TRIGGERLEFT:
            m_pad_state.set_trigger(0, event.caxis.value);
            break;
        case SDL_CONTROLLER_AXIS_TRIGGERRIGHT:
            m_pad_state.set_trigger(1, event.caxis.value);
            break;
        case SDL_CONTROLLER_AXIS_RIGHTX:
            m_pad_state.set_cursor_stick(0, event.caxis.value);
            break;
        case SDL_CONTROLLER_AXIS_RIGHTY:
            m_pad_state.set_cursor_stick(1, event.caxis.value);
            break;
        default:
            break;
        }
        return true;
    default:
        return false;
    }
}

// 待ち行列にあるパッドの出来事だけを先に取り出して状態機械へ流す(kbhit 用)。
void SDLWrapper::pad_pump_events()
{
    SDL_Event events[16];
    int count;
    while ((count = SDL_PeepEvents(events, ARRAYSZ(events), SDL_GETEVENT,
                                   SDL_CONTROLLERAXISMOTION,
                                   SDL_CONTROLLERDEVICEREMAPPED)) > 0)
    {
        for (int i = 0; i < count; ++i)
            pad_handle_event(events[i]);
    }
}

void SDLWrapper::pad_update()
{
    // 焦点は毎回窓に訊く(約束 1)。
    const bool focused = m_window
        && (SDL_GetWindowFlags(m_window) & SDL_WINDOW_INPUT_FOCUS);
    if (focused && !m_pad_focused)
        pad_forget(); // 焦点が戻った。握ったままを走らせない(約束 2)
    m_pad_focused = focused;
    m_pad_state.update(SDL_GetTicks(), focused,
                       Options.tile_key_repeat_delay);
    int dx, dy;
    if (m_pad_state.cursor_motion(SDL_GetTicks(), focused, dx, dy))
        pad_move_cursor(dx, dy);
#ifdef __ANDROID__
    _pad_send_labels();
#endif
}

bool SDLWrapper::pad_take_key(int &key)
{
    pad_output out;
    while (m_pad_state.take_output(out))
    {
        if (pad_click(out))
            continue; // マウスの出来事として待ち行列に積んだ
        key = _pad_output_to_key(out);
        _pad_log_key(out, key);
        return true;
    }
    return false;
}

// マウスのカーソルの今の位置(窓の座標)。SDL_GetMouseState は窓に届いた
// 動きの出来事を読むまで古いままなので、OS のカーソルの位置から直接出す。
#ifdef __ANDROID__
// Android には OS のマウスのカーソルが無いので、パッドのカーソルの位置はここで持つ
// (GAMEPAD_DESIGN.md §9.2)。触れたとき・マウスの出来事が来たときはその位置に合わせ
// (wait_event)、右スティックでは動きの出来事を自分で積んで動かす。-1 はまだ無い。
static int _pad_cursor_x = -1, _pad_cursor_y = -1;
#endif

bool SDLWrapper::pad_mouse_position(int &x, int &y)
{
#ifdef __ANDROID__
    if (!m_window)
        return false;
    int w, h;
    SDL_GetWindowSize(m_window, &w, &h);
    if (w <= 0 || h <= 0)
        return false;
    if (_pad_cursor_x < 0)
    {
        // まだ一度も触れていなければ、画面の真ん中から
        _pad_cursor_x = w / 2;
        _pad_cursor_y = h / 2;
    }
    x = max(0, min(w - 1, _pad_cursor_x));
    y = max(0, min(h - 1, _pad_cursor_y));
    return true;
#else
    if (!m_window)
        return false;
    int gx, gy, wx, wy, w, h;
    SDL_GetGlobalMouseState(&gx, &gy);
    SDL_GetWindowPosition(m_window, &wx, &wy);
    SDL_GetWindowSize(m_window, &w, &h);
    if (w <= 0 || h <= 0)
        return false;
    x = max(0, min(w - 1, gx - wx));
    y = max(0, min(h - 1, gy - wy));
    return true;
#endif
}

// 右スティックの分だけマウスのカーソルを動かす(GAMEPAD_DESIGN.md §2.2)。
// 窓には OS から本物のマウスの動きが届くので、あとはマウスと同じ道を通る。
void SDLWrapper::pad_move_cursor(int dx, int dy)
{
    int x, y, w, h;
    if (!pad_mouse_position(x, y))
        return;
    SDL_GetWindowSize(m_window, &w, &h);
    const int nx = max(0, min(w - 1, x + dx));
    const int ny = max(0, min(h - 1, y + dy));
    if (nx == x && ny == y)
        return;
#ifdef __ANDROID__
    // OS のカーソルが無いので、マウスの動きの出来事を自分で積む。位置はすぐ覚える
    // (積んだ出来事を読む前に次の刻みが来ても、続きから動かすため)。
    _pad_cursor_x = nx;
    _pad_cursor_y = ny;
    SDL_Event ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = SDL_MOUSEMOTION;
    ev.motion.timestamp = SDL_GetTicks();
    ev.motion.windowID = SDL_GetWindowID(m_window);
    ev.motion.x = nx;
    ev.motion.y = ny;
    ev.motion.xrel = nx - x;
    ev.motion.yrel = ny - y;
    SDL_PushEvent(&ev);
#else
    SDL_WarpMouseInWindow(m_window, nx, ny);
#endif
    if (_pad_log)
    {
        fprintf(_pad_log, "%u cursor %d,%d -> %d,%d\n", SDL_GetTicks(),
                x, y, nx, ny);
        fflush(_pad_log);
    }
}

// 単独押しの L3・R3 はマウスの左・右クリックで固定。カーソルの今の位置で
// 押して離す出来事を積む。それ以外の押しなら何もせず false。
bool SDLWrapper::pad_click(const pad_output &out)
{
    if (out.is_direction || out.mods != 0
        || out.button != PAD_L3 && out.button != PAD_R3)
    {
        return false;
    }
    int x, y;
    if (!pad_mouse_position(x, y))
        return true; // 窓が無い。押しは捨てる
    SDL_Event ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = SDL_MOUSEBUTTONDOWN;
    ev.button.timestamp = SDL_GetTicks();
    ev.button.windowID = SDL_GetWindowID(m_window);
    ev.button.button = out.button == PAD_L3 ? SDL_BUTTON_LEFT
                                            : SDL_BUTTON_RIGHT;
    ev.button.state = SDL_PRESSED;
    ev.button.clicks = 1;
    ev.button.x = x;
    ev.button.y = y;
    SDL_PushEvent(&ev);
    ev.type = SDL_MOUSEBUTTONUP;
    ev.button.state = SDL_RELEASED;
    SDL_PushEvent(&ev);
    if (_pad_log)
    {
        fprintf(_pad_log, "%u %s -> %s click %d,%d%s\n", SDL_GetTicks(),
                pad_button_name(out.button),
                out.button == PAD_L3 ? "left" : "right", x, y,
                _pad_in_menu() ? " [menu]" : ui::has_layout() ? " [ui]" : "");
        fflush(_pad_log);
    }
    return true;
}

SDLWrapper::SDLWrapper():
    m_window(nullptr), m_context(nullptr), prev_keycode(0),
    m_pad(nullptr), m_pad_id(-1), m_pad_focused(false)
{
    m_cursors.fill(nullptr);
}

SDLWrapper::~SDLWrapper()
{
    if (m_pad)
        SDL_GameControllerClose(m_pad);
    for (const auto& cursor : m_cursors)
        if (cursor)
            SDL_FreeCursor(cursor);
    if (m_context)
        SDL_GL_DeleteContext(m_context);
    if (m_window)
        SDL_DestroyWindow(m_window);
    SDL_Quit();
}

int SDLWrapper::init(coord_def *m_windowsz)
{
    // Do SDL initialization
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_TIMER) != 0)
    {
        printf("Failed to initialise SDL: %s\n", SDL_GetError());
        return false;
    }

    // ゲームパッド。起こせなくてもゲームは続ける(パッド無しで今までどおり)。
    // すでに繋がっているパッドは SDL_CONTROLLERDEVICEADDED で届く。
    if (SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER) != 0)
        printf("Failed to initialise game controllers: %s\n", SDL_GetError());
    if (const char *log = getenv("CRAWL_PAD_LOG"))
        _pad_log = fopen_u(log, "a");
    if (const char *script = getenv("CRAWL_PAD_TEST"))
    {
        _pad_parse_test_script(script);
        if (!_pad_test_script.steps.empty())
        {
            SDL_AddTimer(max<uint32_t>(1, _pad_test_script.steps[0].at),
                         _pad_script_timer, &_pad_test_script);
        }
    }

    int cur_display;
#ifdef __ANDROID__
    cur_display = 0;
#else
    // find the current display, based on the mouse position
    // TODO: probably want to allow configuring this?
    int mouse_x, mouse_y;
    SDL_GetGlobalMouseState(&mouse_x, &mouse_y);

    int displays = SDL_GetNumVideoDisplays();
    for (cur_display = 0; cur_display < displays; cur_display++)
    {
        SDL_Rect bounds;
        SDL_GetDisplayBounds(cur_display, &bounds);
        if (mouse_x >= bounds.x && mouse_y >= bounds.y &&
            mouse_x < bounds.x + bounds.w && mouse_y < bounds.y + bounds.h)
        {
            break;
        }
    }
    if (cur_display >= displays)
        cur_display = 0; // can this happen?
#endif

    SDL_DisplayMode display_mode;
    SDL_GetDesktopDisplayMode(cur_display, &display_mode);

    _desktop_width = display_mode.w;
    _desktop_height = display_mode.h;

#ifdef __ANDROID__
    SDL_StartTextInput();
    Options.game_scale = min(_desktop_width, _desktop_height)/1080+1;
    // Request OpenGL ES 1.0 context
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 1);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
    SDL_SetHint(SDL_HINT_ANDROID_SEPARATE_MOUSE_AND_TOUCH, "1");
    SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "1");
#endif

    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    glDebug("SDL_GL_DOUBLEBUFFER");
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 8);
    glDebug("SDL_GL_DEPTH_SIZE 8");
    SDL_GL_SetAttribute(SDL_GL_RED_SIZE, 8);
    glDebug("SDL_GL_RED_SIZE 8");
    SDL_GL_SetAttribute(SDL_GL_GREEN_SIZE, 8);
    glDebug("SDL_GL_GREEN_SIZE 8");
    SDL_GL_SetAttribute(SDL_GL_BLUE_SIZE, 8);
    glDebug("SDL_GL_BLUE_SIZE 8");
    SDL_GL_SetAttribute(SDL_GL_ALPHA_SIZE, 8);
    glDebug("SDL_GL_ALPHA_SIZE 8");

    SDL_SetHint(SDL_HINT_VIDEO_HIGHDPI_DISABLED, "0");

#ifdef USE_GLES
    unsigned int flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI;
#else
    unsigned int flags = SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE
                         | SDL_WINDOW_ALLOW_HIGHDPI;
#endif

    bool too_small = (_desktop_width < 1024 || _desktop_height < 800);
    if (Options.tile_full_screen == SCREENMODE_FULL
        || too_small && Options.tile_full_screen == SCREENMODE_AUTO)
    {
        flags |= SDL_WINDOW_FULLSCREEN;
    }

    if (flags & SDL_WINDOW_FULLSCREEN)
    {
        const int x = Options.tile_window_width;
        const int y = Options.tile_window_height;
        // By default, fill the whole screen.
        m_windowsz->x = (x > 0) ? x : _desktop_width;
        m_windowsz->y = (y > 0) ? y : _desktop_height;
    }
    else
    {
        int y = Options.tile_window_height;
        int x = Options.tile_window_width;
        x = (x > 0) ? x : _desktop_width + x;
        y = (y > 0) ? y : _desktop_height + y;
        if (Options.tile_window_ratio > 0)
            x = min(x, y * Options.tile_window_ratio / 1000);
        if (Options.tile_window_limit_size)
        {
            m_windowsz->x = max(MIN_SDL_WINDOW_SIZE_X, x);
            m_windowsz->y = max(MIN_SDL_WINDOW_SIZE_Y, y);
        }
        else
        {
            m_windowsz->x = x;
            m_windowsz->y = y;
        }

#ifdef TARGET_OS_WINDOWS
        set_window_placement(m_windowsz);
#endif
    }

    string title = string(CRAWL " ") + Version::Long;
    m_window = SDL_CreateWindow(title.c_str(),
                                SDL_WINDOWPOS_CENTERED_DISPLAY(cur_display),
                                SDL_WINDOWPOS_CENTERED_DISPLAY(cur_display),
                                m_windowsz->x, m_windowsz->y, flags);
    glDebug("SDL_CreateWindow");
    if (!m_window)
    {
#ifdef __ANDROID__
        __android_log_print(ANDROID_LOG_INFO, "Crawl",
                            "Failed to create window: %s", SDL_GetError());
#endif
        printf("Failed to create window: %s\n", SDL_GetError());
        return false;
    }

    m_context = SDL_GL_CreateContext(m_window);

    // The following two lines are a part of the magical dance needed to get
    // Mojave to work with the version of SDL2 we are using.
    SDL_PumpEvents();
    SDL_SetWindowSize(m_window, m_windowsz->x, m_windowsz->y);

    glDebug("SDL_GL_CreateContext");
    if (!m_context)
    {
#ifdef __ANDROID__
        __android_log_print(ANDROID_LOG_INFO, "Crawl",
                            "Failed to create GL context: %s", SDL_GetError());
#endif
        printf("Failed to create GL context: %s\n", SDL_GetError());
        return false;
    }

    int x, y;
    SDL_GetWindowSize(m_window, &x, &y);
    m_windowsz->x = display_density.apply_game_scale(x);
    m_windowsz->y = display_density.apply_game_scale(y);
    init_hidpi();

    SDL_GL_GetDrawableSize(m_window, &x, &y);
    if (Options.tile_window_limit_size)
    {
        SDL_SetWindowMinimumSize(m_window, MIN_SDL_WINDOW_SIZE_X,
                                 MIN_SDL_WINDOW_SIZE_Y);
    }

#ifndef __ANDROID__
    SDL_EnableScreenSaver();
#else
    SDL_DisableScreenSaver();
#endif

    return true;
}

int SDLWrapper::screen_width() const
{
    int w, dummy;
    SDL_GetWindowSize(m_window, &w, &dummy);
    return display_density.apply_game_scale(w);
}

int SDLWrapper::screen_height() const
{
    int dummy, h;
    SDL_GetWindowSize(m_window, &dummy, &h);
    return display_density.apply_game_scale(h);
}

int SDLWrapper::desktop_width() const
{
    return _desktop_width;
}

int SDLWrapper::desktop_height() const
{
    return _desktop_height;
}

void SDLWrapper::set_window_title(const char *title)
{
    SDL_SetWindowTitle(m_window, title);
}

bool SDLWrapper::set_window_icon(const char* icon_name)
{
    string icon_path = datafile_path(icon_name, false, true);
    if (!icon_path.size())
    {
        mprf(MSGCH_ERROR, "Unable to find window icon '%s'", icon_name);
        return false;
    }

    SDL_Surface *surf = load_image(icon_path.c_str());
    if (!surf)
    {
#ifdef __ANDROID__
        __android_log_print(ANDROID_LOG_INFO, "Crawl",
                            "Failed to load icon: %s", SDL_GetError());
#endif
        mprf(MSGCH_ERROR, "Failed to load icon '%s': %s\n", icon_path.c_str(),
                                                                SDL_GetError());
        return false;
    }
    SDL_SetWindowIcon(m_window, surf);
    SDL_FreeSurface(surf);
    return true;
}

#ifdef TARGET_OS_WINDOWS
void SDLWrapper::set_window_placement(coord_def *m_windowsz)
{
    // We move the window if it overlaps the taskbar.
    const int title_bar = 29; // Title bar
    const int border = 3; // Window border
    int delta_x = (wm->desktop_width() - m_windowsz->x) / 2;
    int delta_y = (wm->desktop_height() - m_windowsz->y) / 2;
    taskbar_pos tpos = get_taskbar_pos();
    int tsize = get_taskbar_size();

    if (tpos == TASKBAR_TOP)
        tsize += title_bar;
    else
        tsize += border;

    int overlap = tsize - (tpos & TASKBAR_H ? delta_y : delta_x);

    if (overlap > 0)
    {
        char env_str[50];
        int x = delta_x;
        int y = delta_y;

        if (tpos & TASKBAR_H)
            y += tpos == TASKBAR_TOP ? overlap : -overlap;
        else
            x += tpos == TASKBAR_LEFT ? overlap : -overlap;

        // Keep the window in the screen.
        x = max(x, border);
        y = max(y, title_bar);

        //We resize the window so that it fits in the screen.
        m_windowsz->x = min(m_windowsz->x, wm->desktop_width()
                            - (tpos & TASKBAR_V ? tsize : 0)
                            - border * 2);
        m_windowsz->y = min(m_windowsz->y, wm->desktop_height()
                            - (tpos & TASKBAR_H ? tsize : 0)
                            - (tpos & TASKBAR_TOP ? 0 : title_bar)
                            - border);
        snprintf(env_str, sizeof(env_str), "SDL_VIDEO_WINDOW_POS=%d,%d", x, y);
        putenv(env_str);
    }
    else
    {
        putenv("SDL_VIDEO_WINDOW_POS=center");
        putenv("SDL_VIDEO_CENTERED=1");
    }
}
#endif

bool SDLWrapper::init_hidpi()
{
    coord_def windowsz;
    coord_def drawablesz;
    // window size is in logical pixels
    SDL_GetWindowSize(m_window, &(windowsz.x), &(windowsz.y));
    // drawable size is in device pixels
    SDL_GL_GetDrawableSize(m_window, &(drawablesz.x), &(drawablesz.y));
    return display_density.update(drawablesz.x, windowsz.x, Options.game_scale);
}

void SDLWrapper::resize(coord_def &m_windowsz)
{
    coord_def m_drawablesz;
    init_hidpi();
    SDL_GL_GetDrawableSize(m_window, &(m_drawablesz.x), &(m_drawablesz.y));
    glmanager->reset_view_for_resize(m_windowsz, m_drawablesz);
}

unsigned int SDLWrapper::get_ticks() const
{
    return SDL_GetTicks();
}

unsigned char SDLWrapper::get_mod_state() const
{
    return _kmod_to_mod(SDL_GetModState());
}

void SDLWrapper::set_mod_state(tiles_key_mod mod)
{
    SDL_Keymod set_to;
    switch (mod)
    {
    case TILES_MOD_NONE:
        set_to = KMOD_NONE;
        break;
    case TILES_MOD_SHIFT:
        set_to = KMOD_LSHIFT;
        break;
    case TILES_MOD_CTRL:
        set_to = KMOD_LCTRL;
        break;
    case TILES_MOD_ALT:
        set_to = KMOD_LALT;
        break;
    default:
        set_to = KMOD_NONE;
        break;
    }

    SDL_SetModState(set_to);
}

void SDLWrapper::set_mouse_cursor(mouse_cursor_type type)
{
    SDL_Cursor *cursor = m_cursors[type];

    if (!cursor)
    {
        SDL_SystemCursor sdl_cursor_id;
        switch (type)
        {
            case MOUSE_CURSOR_ARROW:
                sdl_cursor_id = SDL_SYSTEM_CURSOR_ARROW;
                break;
            case MOUSE_CURSOR_POINTER:
                sdl_cursor_id = SDL_SYSTEM_CURSOR_HAND;
                break;
            default:
                die("bad mouse cursor type");
        }
        cursor = m_cursors[type] = SDL_CreateSystemCursor(sdl_cursor_id);
        if (!cursor)
        {
            printf("Failed to create cursor: %s\n", SDL_GetError());
            return;
        }
    }

    SDL_SetCursor(cursor);
}

unsigned short SDLWrapper::get_mouse_state(int *x, int *y) const
{
    Uint32 state = SDL_GetMouseState(x, y);
    if (x)
        *x = display_density.apply_game_scale(*x);
    if (y)
        *y = display_density.apply_game_scale(*y);
    unsigned short ret = 0;
    if (state & SDL_BUTTON(SDL_BUTTON_LEFT))
        ret |= wm_mouse_event::LEFT;
    if (state & SDL_BUTTON(SDL_BUTTON_RIGHT))
        ret |= wm_mouse_event::RIGHT;
    if (state & SDL_BUTTON(SDL_BUTTON_MIDDLE))
        ret |= wm_mouse_event::MIDDLE;
    return ret;
}

string SDLWrapper::get_clipboard()
{
    string result;
    char *clip = SDL_GetClipboardText();
    if (!clip)
        return result;
    result = string(clip);
    SDL_free(clip);
    return result;
}

bool SDLWrapper::has_clipboard()
{
    return SDL_HasClipboardText() == SDL_TRUE;
}

static char32_t _key_suppresses_textinput(int keycode)
{
    char result_char = 0;
    char32_t result = 0;
    switch (keycode)
    {
    case SDLK_KP_5:
    case SDLK_CLEAR:
        result_char = '5';
        break;
    case SDLK_KP_8:
    case SDLK_UP:
        result_char = '8';
        break;
    case SDLK_KP_2:
    case SDLK_DOWN:
        result_char = '2';
        break;
    case SDLK_KP_4:
    case SDLK_LEFT:
        result_char = '4';
        break;
    case SDLK_KP_6:
    case SDLK_RIGHT:
        result_char = '6';
        break;
    case SDLK_KP_0:
    case SDLK_INSERT:
        result_char = '0';
        break;
    case SDLK_KP_7:
    case SDLK_HOME:
        result_char = '7';
        break;
    case SDLK_KP_1:
    case SDLK_END:
        result_char = '1';
        break;
    case SDLK_KP_9:
    case SDLK_PAGEUP:
        result_char = '9';
        break;
    case SDLK_KP_3:
    case SDLK_PAGEDOWN:
        result_char = '3';
        break;
    case SDLK_KP_PERIOD:
    case SDLK_DELETE:      result_char = '.'; break;
    case SDLK_KP_MULTIPLY: result_char = '*'; break;
    case SDLK_KP_DIVIDE:   result_char = '/'; break;
    case SDLK_KP_EQUALS:   result_char = '='; break;
    case SDLK_KP_PLUS:     result_char = '+'; break;
    case SDLK_KP_MINUS:    result_char = '-'; break;
    }
    if (result_char)
        utf8towc(&result, &result_char);
    return result;
}

int SDLWrapper::send_textinput(wm_event *event)
{
    event->type = WME_KEYDOWN;
    do
    {
        // pop a key off the input queue
        char32_t wc;
        int wc_bytelen = utf8towc(&wc, m_textinput_queue.c_str());
        m_textinput_queue.erase(0, wc_bytelen);

        // SDL2 on linux sends an apparently spurious '=' text event for ctrl-=,
        // but not for key combinations like ctrl-f (no 'f' text event is sent).
        // this is relevant only for ctrl-- and ctrl-= bindings at the moment,
        // and I'm somewhat nervous about blocking genuine text entry via the alt
        // key, so for the moment this only blocklists text events with ctrl held
        bool nontext_modifier_held = wm->get_mod_state() & TILES_MOD_CTRL;

        bool should_suppress = prev_keycode && _key_suppresses_textinput(prev_keycode) == wc;
        if (nontext_modifier_held || should_suppress)
        {
            prev_keycode = 0;
            if (!m_textinput_queue.empty())
                continue;
            event->key.keysym.sym = CK_NO_KEY;
            return 1;
        }
        event->key.keysym.sym = wc;
    }
    while (false);

    return 1;
}

int SDLWrapper::wait_event(wm_event *event, int timeout)
{
    SDL_Event sdlevent;

    if (!m_textinput_queue.empty())
    {
        int ret = send_textinput(event);
        if (event->key.keysym.sym != CK_NO_KEY)
            return ret;
        // textinput event was suppressed, don't return the event.
        // N.b. it is still possible to return CK_NO_KEY via an SDL_TEXTINPUT
        // event below.
    }

    // パッドの出来事は状態機械へ流し、出すキーがあればそれを返す。方向を
    // 押している間は、リピートの時刻までに必ず起きるよう待ち時間を縮める。
    const unsigned int start = SDL_GetTicks();
    while (true)
    {
        pad_update();
        int padkey;
        if (pad_take_key(padkey))
        {
            event->type = WME_KEYDOWN;
            event->key.state = 1;
            event->key.keysym.scancode = 0;
            event->key.keysym.key_mod = 0;
            event->key.keysym.unicode = padkey;
            event->key.keysym.sym = padkey;
            return 1;
        }

        int wait = timeout;
        if (timeout != INT_MAX)
            wait = max(0, timeout - (int)(SDL_GetTicks() - start));
        const int due = m_pad_state.ms_until_due(SDL_GetTicks());
        const bool pad_wakeup = due >= 0 && due < wait;
        if (pad_wakeup)
            wait = due;

        if (!SDL_WaitEventTimeout(&sdlevent, wait))
        {
            if (pad_wakeup)
                continue;
            return 0;
        }
        if (!pad_handle_event(sdlevent))
            break;
    }

#ifdef __ANDROID__
    // パッドのカーソルを、触れた・マウスの位置に合わせる
    if (sdlevent.type == SDL_MOUSEMOTION)
    {
        _pad_cursor_x = sdlevent.motion.x;
        _pad_cursor_y = sdlevent.motion.y;
    }
    else if (sdlevent.type == SDL_MOUSEBUTTONDOWN
             || sdlevent.type == SDL_MOUSEBUTTONUP)
    {
        _pad_cursor_x = sdlevent.button.x;
        _pad_cursor_y = sdlevent.button.y;
    }
#endif

    if (sdlevent.type != SDL_TEXTINPUT)
        prev_keycode = 0;

    // translate the SDL_Event into the almost-analogous wm_event
    switch (sdlevent.type)
    {
    case SDL_WINDOWEVENT:
        SDL_SetModState(KMOD_NONE);
        _translate_window_event(sdlevent.window, *event);
        break;
    case SDL_KEYDOWN:
        if (Options.tile_key_repeat_delay <= 0 && sdlevent.key.repeat != 0)
            return 0;
        event->type = WME_KEYDOWN;
        event->key.state = sdlevent.key.state;
        event->key.keysym.scancode = sdlevent.key.keysym.scancode;
        event->key.keysym.key_mod = _get_modifiers(sdlevent.key.keysym);
        event->key.keysym.unicode = sdlevent.key.keysym.sym; // ???
        event->key.keysym.sym = _translate_keysym(sdlevent.key.keysym);
        // n.b. for many "regular" keypresses, a SDL_TEXTINPUT is produced
        // instead. For some cases (e.g. alt-combos), both may be produced.

        if (!event->key.keysym.unicode && event->key.keysym.sym > 0)
            return 0;

        // If we're going to accept this keydown, don't generate subsequent
        // textinput events for the same key. This mechanism assumes that a
        // fake textinput will arrive as the immediately following SDL event.
        prev_keycode = sdlevent.key.keysym.sym;

/*
 * LShift = scancode 0x30; tiles_key_mod 0x1; unicode 0x130; sym 0x130 SDLK_LSHIFT
 * LCtrl  = scancode 0x32; tiles_key_mod 0x2; unicode 0x132; sym 0x132 SDLK_LCTRL
 * LAlt   = scancode 0x34; tiles_key_mod 0x4; unicode 0x134; sym 0x134 SDLK_LALT
 */
        break;
    case SDL_KEYUP:
        event->type = WME_KEYUP;
        event->key.state = sdlevent.key.state;
        event->key.keysym.scancode = sdlevent.key.keysym.scancode;
        event->key.keysym.key_mod = _get_modifiers(sdlevent.key.keysym);
        event->key.keysym.unicode = sdlevent.key.keysym.sym; // ???
        event->key.keysym.sym = _translate_keysym(sdlevent.key.keysym);

        break;
    case SDL_TEXTINPUT:
    {
        ASSERT(m_textinput_queue.empty());
        m_textinput_queue = string(sdlevent.text.text);
        return send_textinput(event);
    }
    case SDL_MOUSEMOTION:
        event->type = WME_MOUSEMOTION;
        _translate_event(sdlevent.motion, event->mouse_event);
        break;
    case SDL_MOUSEBUTTONUP:
        event->type = WME_MOUSEBUTTONUP;
        _translate_event(sdlevent.button, event->mouse_event);
        break;
    case SDL_MOUSEBUTTONDOWN:
        event->type = WME_MOUSEBUTTONDOWN;
        _translate_event(sdlevent.button, event->mouse_event);
        break;
    case SDL_MOUSEWHEEL:
        event->type = WME_MOUSEWHEEL;
        _translate_wheel_event(sdlevent.wheel, event->mouse_event);
        break;
    case SDL_QUIT:
        event->type = WME_QUIT;
        break;

    // I leave these as the same, because the original tilesdl does, too
    case SDL_USEREVENT:
        event->type = WME_CUSTOMEVENT;
        event->custom.code = sdlevent.user.code;
        event->custom.data1 = sdlevent.user.data1;
        event->custom.data2 = sdlevent.user.data2;
        break;

    default:
        return 0;
    }

    return 1;
}

static unsigned int _timer_callback(unsigned int ticks, void *param)
{
    UNUSED(ticks);

    SDL_Event event;
    memset(&event, 0, sizeof(event));
    event.type = SDL_USEREVENT;
    event.user.data1 = param;
    SDL_PushEvent(&event);
    return 0;
}

unsigned int SDLWrapper::set_timer(unsigned int interval,
                                   wm_timer_callback callback)
{
    return SDL_AddTimer(interval, _timer_callback, reinterpret_cast<void*>(callback));
}

void SDLWrapper::remove_timer(unsigned int& timer_id)
{
    if (timer_id)
    {
        SDL_RemoveTimer(timer_id);
        timer_id = 0;
    }
}

void SDLWrapper::swap_buffers()
{
    SDL_GL_SwapWindow(m_window);
}

void SDLWrapper::delay(unsigned int ms)
{
    SDL_Delay(ms);
}

bool SDLWrapper::next_event_is(wm_event_type type)
{
    // check for enqueued characters from a multi-char textinput event
    // count is floored to 1 for consistency with other event types
    if (type == WME_KEYDOWN && m_textinput_queue.size() > 0)
        return true;

    // Look for the presence of any keyboard events in the queue.
    Uint32 event;
    switch (type)
    {
    case WME_ACTIVEEVENT:
    case WME_RESIZE: // XXX
    case WME_MOVE:
    case WME_EXPOSE: // XXX
        event = SDL_WINDOWEVENT;
        break;

    case WME_KEYDOWN:
        event = SDL_KEYDOWN;
        break;

    case WME_KEYUP:
        event = SDL_KEYUP;
        break;

    case WME_MOUSEMOTION:
        event = SDL_MOUSEMOTION;
        break;

    case WME_MOUSEBUTTONUP:
        event = SDL_MOUSEBUTTONUP;
        break;

    case WME_MOUSEBUTTONDOWN:
        event = SDL_MOUSEBUTTONDOWN;
        break;

    case WME_MOUSEWHEEL:
        event = SDL_MOUSEWHEEL;
        break;

    case WME_QUIT:
        event = SDL_QUIT;
        break;

    case WME_CUSTOMEVENT:
        event = SDL_USEREVENT;
        break;

    default:
        // Error
        return 0;
    }

    SDL_Event store;
    SDL_PumpEvents();

    // パッドが出すキーもキー入力として数える(自動探索などを止める kbhit 用)。
    if (type == WME_KEYDOWN)
    {
        pad_pump_events();
        pad_update();
        if (m_pad_state.has_output())
        {
            if (_pad_log)
            {
                fprintf(_pad_log, "%u kbhit\n", SDL_GetTicks());
                fflush(_pad_log);
            }
            return true;
        }
    }

    // Note: this returns -1 for error.
    int count = SDL_PeepEvents(&store, 1, SDL_PEEKEVENT, event, event);
    if (type == WME_KEYDOWN)
        count += SDL_PeepEvents(&store, 1, SDL_PEEKEVENT, SDL_TEXTINPUT, SDL_TEXTINPUT);
    ASSERT(count >= 0);

    return count != 0;
}

bool SDLWrapper::load_texture(GenericTexture *tex, const char *filename,
                              MipMapOptions mip_opt, unsigned int &orig_width,
                              unsigned int &orig_height, tex_proc_func proc,
                              bool force_power_of_two)
{
    char acBuffer[512];

    string tex_path = datafile_path(filename);

    if (tex_path.c_str()[0] == 0)
    {
#ifdef __ANDROID__
        __android_log_print(ANDROID_LOG_INFO, "Crawl",
                            "Couldn't find texture '%s'.", filename);
#endif
        fprintf(stderr, "Couldn't find texture '%s'.\n", filename);
        return false;
    }

    SDL_Surface *img = load_image(tex_path.c_str());

    if (!img)
    {
#ifdef __ANDROID__
        __android_log_print(ANDROID_LOG_INFO, "Crawl",
                            "Couldn't load texture '%s'.", tex_path.c_str());
#endif
        fprintf(stderr, "Couldn't load texture '%s'.\n", tex_path.c_str());
        return false;
    }

    unsigned int bpp = img->format->BytesPerPixel;
    glmanager->pixelstore_unpack_alignment(1);

    // Determine texture format
    unsigned char *pixels = (unsigned char*)img->pixels;

    int new_width;
    int new_height;
    if (force_power_of_two)
    {
        new_width = 1;
        while (new_width < img->w)
            new_width *= 2;

        new_height = 1;
        while (new_height < img->h)
            new_height *= 2;
    }
    else
    {
        new_width = img->w;
        new_height = img->h;
    }

    // GLenum texture_format
    if (bpp == 4)
    {
        // Even if the size is the same, still go through
        // SDL_GetRGBA to put the image in the right format.
        SDL_LockSurface(img);
        pixels = new unsigned char[4 * new_width * new_height];
        memset(pixels, 0, 4 * new_width * new_height);

        int dest = 0;
        for (int y = 0; y < img->h; y++)
        {
            for (int x = 0; x < img->w; x++)
            {
                unsigned char *p = ((unsigned char*)img->pixels
                                  + y * img->pitch + x * bpp);
                unsigned int pixel = *(unsigned int*)p;
                SDL_GetRGBA(pixel, img->format, &pixels[dest],
                            &pixels[dest+1], &pixels[dest+2],
                            &pixels[dest+3]);
                dest += 4;
            }
            dest += 4 * (new_width - img->w);
        }

        SDL_UnlockSurface(img);
    }
    else if (bpp == 3)
    {
        if (new_width != img->w || new_height != img->h)
        {
            SDL_LockSurface(img);
            pixels = new unsigned char[4 * new_width * new_height];
            memset(pixels, 0, 4 * new_width * new_height);

            int dest = 0;
            for (int y = 0; y < img->h; y++)
            {
                for (int x = 0; x < img->w; x++)
                {
                    unsigned char *p = ((unsigned char*)img->pixels
                                       + y * img->pitch + x * bpp);
                    unsigned int pixel;
                    if (SDL_BYTEORDER == SDL_BIG_ENDIAN)
                        pixel = p[0] << 16 | p[1] << 8 | p[2];
                    else
                        pixel = p[0] | p[1] << 8 | p[2] << 16;
                    SDL_GetRGBA(pixel, img->format, &pixels[dest],
                                &pixels[dest+1], &pixels[dest+2],
                                &pixels[dest+3]);
                    dest += 4;
                }
                dest += 4 * (new_width - img->w);
            }

            SDL_UnlockSurface(img);
        }
    }
    else if (bpp == 1)
    {
        // need to depalettize
        SDL_LockSurface(img);

        pixels = new unsigned char[4 * new_width * new_height];

        SDL_Palette* pal = img->format->palette;
        ASSERT(pal);
        ASSERT(pal->colors);

        int src = 0;
        int dest = 0;
        for (int y = 0; y < img->h; y++)
        {
            int x;
            for (x = 0; x < img->w; x++)
            {
                unsigned int index = ((unsigned char*)img->pixels)[src+x];
                pixels[dest*4    ] = pal->colors[index].r;
                pixels[dest*4 + 1] = pal->colors[index].g;
                pixels[dest*4 + 2] = pal->colors[index].b;
                pixels[dest*4 + 3] = pal->colors[index].a;
                dest++;
            }
            while (x++ < new_width)
            {
                // Extend to the right with transparent pixels
                pixels[dest*4    ] = 0;
                pixels[dest*4 + 1] = 0;
                pixels[dest*4 + 2] = 0;
                pixels[dest*4 + 3] = 0;
                dest++;
            }
            src += img->pitch;
        }
        while (dest < new_width * new_height)
        {
            // Extend down with transparent pixels
            pixels[dest*4    ] = 0;
            pixels[dest*4 + 1] = 0;
            pixels[dest*4 + 2] = 0;
            pixels[dest*4 + 3] = 0;
            dest++;
        }

        SDL_UnlockSurface(img);
    }
    else
    {
        printf("Warning: unsupported format, bpp = %d for '%s'\n",
               bpp, acBuffer);
        return false;
    }

    bool success = false;
    if (!proc || proc(pixels, new_width, new_height))
    {
        // TODO: could fail if texture is too large / if there are opengl errs
        opengl::check_texture_size(filename, new_width, new_height);
        success |= tex->load_texture(pixels, new_width, new_height, mip_opt);
        opengl::flush_opengl_errors();
    }

    // If conversion has occurred, delete converted data.
    if (pixels != img->pixels)
        delete[] pixels;

    orig_width  = img->w;
    orig_height = img->h;

    SDL_FreeSurface(img);

    return success;
}

SDL_Surface *SDLWrapper::load_image(const char *file) const
{
    SDL_Surface *surf = nullptr;
    FILE *imgfile = fopen_u(file, "rb");
    if (imgfile)
    {
        SDL_RWops *rw = SDL_RWFromFP(imgfile, SDL_FALSE);
        if (rw)
        {
            surf = IMG_Load_RW(rw, 0);
            SDL_RWclose(rw);
        }
        fclose(imgfile);
    }

    if (!surf)
        return nullptr;

    return surf;
}

void SDLWrapper::glDebug(const char* msg)
{
    UNUSED(msg);
}
#endif // USE_SDL
#endif // USE_TILE_LOCAL
