// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <array>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "Common/CommonTypes.h"
#include "Core/GameMods/GameMods.h"
#include "Core/SelfUpdate/SelfUpdate.h"
#include "VideoCommon/VR/FrameUI/Online.h"
#include "VideoCommon/VR/FrameUI/FileList.h"
#include "VideoCommon/VR/FrameUI/MenuSettings.h"
#include "VideoCommon/VR/FrameUI/PadArt.h"
#include "VideoCommon/VR/FrameUI/PadEdit.h"
#include "VideoCommon/VR/FrameUI/Stats.h"
#include "VideoCommon/VR/FrameUI/games_snapshot.h"
#include "VideoCommon/VR/FrameUI/list_scroll.h"
#include "VideoCommon/VR/FrameUI/md3.h"

// The VR menu: what is on it for a state, and its drawing, in Azahar for Frame's menu style (its
// size, rail and Material 3 parts). Laying out and drawing are apart so the pointer's thread can
// find what it is on while another draws. No OpenXR here (unit tested).
namespace VR::UI
{
enum class MenuTab
{
  Main,
  Games,
  Position,
  Stats,
  Controls,
  Mods,
  Online,
  Settings,
};

enum class MenuItem
{
  None,
  TabMain,
  TabGames,
  TabPosition,
  TabStats,
  TabControls,
  TabMods,
  TabOnline,
  TabSettings,
  Resume,
  SaveState,
  LoadState,
  Restart,
  Screenshot,
  Home,
  Back,
  Slot,
  AutosaveCard,
  AutosaveEntry,
  AutosaveList,
  AutosaveSettings,
  UndoLoad,
  ControlsPage,
  Controller,  // a Wii game's: the index is its VRWiiController::Choice
  ControlsScope,
  ControlsMore,
  PadProfile,
  EditControls,
  EditChip,  // the index is its PadTarget
  EditCancel,
  EditReset,
  EditDone,
  ModsList,
  ModSwitch,
  ModGet,
  ModCancel,
  ModRemove,
  ModUpdate,
  ModEdition,   // a pack's drop-down
  ModChoice,    // one of a Wii U graphic pack's: the index is the row's, for GetModChoice
  ModGroup,     // opens and closes it: the index is its first item's
  ModAddFile,   // its Add from File
  ModLink,      // where to get it
  ModAddFolder,  // a disc image edition: Games > Add Folder
  ModsPrevious,
  ModsNext,
  ResetScreen,
  MoveScreens,
  QuickSave,
  QuickLoad,
  FastForward,
  SwapScreens,
  HideSecondaryScreen,
  Stop,
  SwitchToFlat,
  // A row's setting: the index is its SettingId.
  Setting,
  Section,
  Scope,
  ScopeMore,
  GameTile,     // the index is in the list
  GameOptions,  // its three dots
  GamesChip,    // the index is a SystemFilter
  GamesSort,
  GamesSearch,       // the button, the field, the chip with the search
  GamesSearchClear,
  GamesAddFolder,
  FilePlace,
  FileRow,  // -1: the folder it is in
  FileAdd,
  GamesKey,          // the index is the letter; '\b', '\n': Backspace, Done
  Update,            // the update's button on the Games tab
  ReportProblem,  // in Settings, General
  DownloadThumbnails,
  ControlsLink,
  About,
  Optimize,       // in Settings, Graphics
  ImportLossless,  // in Settings, Graphics, under Frame Generation
  Support,
  AchievementsAccount,  // on the Online tab
  SteamGridDbKey,
  UnlockSounds,        // opens the page
  UnlockSoundConsole,  // on it: GameCube, Wii
  UnlockSoundChoice,
  RomMServer,
  RomMGames,    // opens the page
  RomMSignIn,   // on it: or stops waiting
  RomMSignOut,
  RomMConsole,  // GameCube, Wii, N64
  RomMSearch,
  RomMRow,      // the index is in the page's games
  RomMPrevious,
  RomMNext,
  TextKey,  // the index is the letter, as TextEntry::Type
  TextShow,
  TextPaste,
  Scrollbar,
  Popup,
  PopupOption,
};

// Main's pages.
enum class MenuPage
{
  Main,
  Save,
  Load,
  EditControls,  // on the Controls tab
  Files,         // on the Games tab: Add Folder, Use My Own Image; on Mods: Add from File
  TextEntry,     // on the Online tab: a name, a password or a key
  RomM,          // on the Online tab: the server's games
  UnlockSounds,  // on the Online tab
};

constexpr int NUM_SLOTS = 10;
constexpr int MODS_PER_PAGE = 5;

struct MenuAutosave
{
  std::string path;
  std::string picture;  // a PNG, or empty
  std::string ago;      // "3 Minutes Ago"
  std::string time;     // "2026-11-24 10:14"
  std::string clock;    // "10:14"

  bool operator==(const MenuAutosave&) const = default;
};

// A game's save states.
struct MenuSaves
{
  std::array<std::string, NUM_SLOTS> slots;  // when, or empty
  std::vector<MenuAutosave> autosaves;       // newest first
  bool has_quick_save = false;

  bool operator==(const MenuSaves&) const = default;
};

// The Games tab.
struct MenuGames
{
  enum class Popup
  {
    None,
    Sort,
    Options,
    Covers,  // Choose Another Cover's
    Question,
    Crash,  // of the last run
  };
  // Of a tile's menu.
  enum Option
  {
    Play,
    Favourite,
    AnotherCover,
    NoCover,
    OwnImage,
    ResetCover,
    NUM_OPTIONS,
  };
  // Of the question.
  enum Answer
  {
    Cancel,
    Start,
    SaveReport = Start,
  };

  FrameXr::Menu::GamesList list;
  bool has_window = true;  // where the list is
  std::string running;     // its path in the list
  FrameXr::Menu::SystemFilter chip = FrameXr::Menu::SystemFilter::All;
  FrameXr::Menu::GamesSort sort = FrameXr::Menu::GamesSort::RecentlyPlayed;
  std::vector<int> shown;  // of the list, in this order
  std::string search;
  bool typing = false;  // the keyboard is open
  float scroll = 0.0f;
  Popup popup = Popup::None;
  std::string game;  // whose menu or question it is: its path
  bool loses_progress = false;
  std::string crash_title;
  std::vector<std::string> crash_text;
  float title_scroll = 0.0f;  // of the title pointed at (dp)

  const FrameXr::Menu::GameEntry* Find(int index) const;
  const FrameXr::Menu::GameEntry* FindGame(const std::string& path) const;
  // After the list, the chip or the order changed.
  void UpdateShown();
  // A key of the keyboard. Its tiles are the ones that match.
  void Type(char key);

  bool operator==(const MenuGames&) const = default;
};

// The page of folders.
struct MenuFiles
{
  FilePurpose purpose = FilePurpose::Folder;
  std::string game;  // whose image: its path
  std::string pack;  // Add from File's
  std::string wanted;  // what is being read
  FileListing listing;
  float scroll = 0.0f;

  bool operator==(const MenuFiles&) const = default;
};

struct MenuState
{
  bool home = false;  // no game: only the Games tab (VrUi::SetHome)
  MenuTab tab = MenuTab::Main;
  MenuPage page = MenuPage::Main;
  bool autosave_list = false;
  MenuSaves saves;
  std::string undo_load;  // "Slot 3 Loaded: 10:22"
  int controls_page = 0;
  PadKind pad = PadKind::GameCube;
  PadLabels pad_labels;
  std::string edit_lock;  // why they cannot be changed
  int controller = -1;    // a Wii game's, in VRWiiController::NAMES; -1: another one
  bool can_choose_controller = true;
  // The mapping in use is this game's own.
  SettingScope pad_scope = SettingScope::Global;
  std::string pad_scope_lock;  // why it cannot be
  // The saved profiles of this controller, as the mapping window lists them, and the game's.
  std::vector<std::string> pad_profiles;
  std::string pad_profile;  // empty: the mapping of every game
  PadEditView edit;

  int mods_list = 0;  // Mods, Textures, VR Patches
  int mods_page = 0;
  std::string open_mod_group;  // GameMods::Item::group, one at a time
  bool mods_ready = false;
  bool mods_changed = false;
  std::vector<GameMods::Item> mods;
  GameMods::Progress mods_progress;

  std::vector<StatsGroup> stats;

  std::string title;
  std::string version;  // of Boto VR
  bool wii = false;
  bool fast_forward = false;
  // Not the Frame's controllers: Position has Move Screens.
  bool other_controllers = false;
  bool lock_screen = false;

  MenuGames games;
  MenuFiles files;
  OnlineView online;
  bool unlock_sounds_wii = false;  // which of them the page shows
  TextEntry text;
  bool can_paste = false;
  // A newer Boto VR (Core/SelfUpdate): a line at the foot of the Games tab.
  SelfUpdate::View update;
  // The hovered one is where the D-Pad is.
  bool focus = false;

  SettingState settings;
  MenuSection section = MenuSection::General;  // of the Settings tab
  std::array<float, NUM_SECTIONS> scroll{};
  // The row with its drop-down menu open.
  SettingId open_setting = SettingId::None;
  bool open_scope = false;  // the menu of the dots
  bool open_pad_scope = false;  // the same on the Controls tab
  bool open_pad_profile = false;
  int pad_profile_page = 0;
  int open_mod_edition = -1;  // the pack, in mods
  int open_mod_choice = -1;   // as ModChoice's index
  int mod_choice_page = 0;

  MenuItem hover = MenuItem::None;
  MenuItem pressed = MenuItem::None;
  int hover_index = 0;
  int hover_option = -1;
  bool show_tooltip = false;  // of what is under the pointer

  bool operator==(const MenuState&) const = default;
};

struct MenuWidget
{
  enum class Kind
  {
    Headline,
    Text,
    Rail,
    Tile,
    Button,
    Segmented,
    Switch,
    Slider,
    Back,
    Slot,
    AutosaveCard,
    AutosaveEntry,
    Popup,
    Snackbar,
    Pad,
    Mod,
    IconButton,
    Header,
    Dropdown,
    Menu,    // an open drop-down menu
    Option,  // of it; drawn with it
    Scrollbar,
    More,  // three dots
    EditPad,
    Chip,
    Choice,  // one of a row of chips: the chosen one is filled
    Guide,   // what to do, in two lines
    StatsRule,  // between two groups of the stats
    Stat,
    GameTile,
    GameOptions,  // drawn with its tile
    GamesChip,
    GamesCount,
    RoundButton,
    SearchField,
    TextField,
    SearchChip,
    NoMatches,
    Key,
    FilePath,
    FileRow,
    Question,
    Action,  // a row that does something
  };

  Kind kind = Kind::Text;
  MenuItem item = MenuItem::None;
  int index = 0;
  FrameXr::Menu::Rect rect;     // what the pointer hits
  FrameXr::Menu::Rect control;  // the control within a row
  std::string label;
  std::string value;
  char32_t icon = 0;
  bool active = false;
  bool disabled = false;
  bool danger = false;
  float t = 0.0f;
  int selected = -1;
  std::vector<std::string> options;
  std::string note;     // under the label
  std::string tooltip;  // what it does, or why it cannot be changed
  // A row of choices: each one's tooltip (empty: `tooltip`).
  std::vector<std::string> option_tooltips;
  // In a list: nothing of it is past this.
  bool clipped = false;
  FrameXr::Menu::Rect clip;
};

// A Wii game's controller on its chip: "Wii Remote + Nunchuk" is "+ Nunchuk" beside "Wii Remote",
// and "Classic Controller" is "Classic".
std::string GetControllerChipLabel(std::string_view name);
// The drawing for a choice of VRWiiController::NAMES, and its name.
PadKind GetControllerPad(int controller);
const char* GetPadName(PadKind kind);
// What the Profile list offers: no profile first, then the saved ones (the game's is among them).
// More than that are on several pages, which the last line turns.
constexpr const char* NO_PAD_PROFILE = "Default";
constexpr const char* MORE_PAD_PROFILES = "More Profiles";
constexpr std::size_t MAX_PAD_PROFILES = 9;
std::vector<std::string> GetPadProfileOptions(const MenuState& state);

// The item and which of its choices a ModChoice is of.
struct ModChoicePlace
{
  int item = 0;
  int choice = 0;
};
std::optional<ModChoicePlace> GetModChoice(const MenuState& state, int index);
// The page of the Mods tab that has the group.
int GetModGroupPage(const MenuState& state, const std::string& group);
constexpr const char* MORE_MOD_OPTIONS = "More";
constexpr int MOD_OPTIONS_PER_PAGE = 8;
// What its drop-down shows. A page of a long list ends in More.
std::vector<std::string> GetModChoiceOptions(const GameMods::Choice& choice, int page);

// The update's line on the Games tab and its button ("": none), or nothing when it is not shown.
struct UpdateLine
{
  std::string text;
  std::string button;
};
std::optional<UpdateLine> GetUpdateLine(const MenuState& state);

// What a widget's tooltip says with the pointer on its choice `option` (-1: none): the choice's
// own, or the widget's.
const std::string& GetTooltip(const MenuWidget& widget, int option);

// The list of a page that scrolls.
struct MenuList
{
  FrameXr::Menu::Scrolling::Bar bar;
  MenuSection section = MenuSection::General;
  float row_h = 0.0f;
  bool games = false;  // the Games tab's
  bool files = false;  // the page of folders
};

float& GetScroll(MenuState* state, const MenuList& list);
float GetScroll(const MenuState& state, const MenuList& list);

// Whether the game goes on behind the menu: a page whose settings show on it.
bool ShowsGame(MenuTab tab, MenuSection section);

// A menu picture: RGBA.
struct MenuPicture
{
  int width = 0;
  int height = 0;
  std::vector<u8> pixels;
};

class VrMenu
{
public:
  // A picture's pixels, or null.
  using GetPicture = std::function<const MenuPicture*(const std::string& path)>;

  // dp; 1 dp is 1.25 mm at 1.2 m, as Azahar's.
  static constexpr float WIDTH = 840.0f;
  static constexpr float HEIGHT = 560.0f;
  static constexpr float METRES_PER_DP = 0.00125f;

  static std::vector<MenuWidget> Layout(const MenuState& state);
  // The page's list, if it has one (its bar is not valid when everything fits).
  // The nearest one from a point in a direction (dx, dy): -1, 0 or 1.
  static const MenuWidget* Next(const std::vector<MenuWidget>& widgets, float x, float y, int dx,
                                int dy);
  // With the D-Pad, off the grid: what can be gone to.
  static bool CanFocus(const MenuWidget& widget, bool popup);
  static std::optional<MenuList> GetList(const MenuState& state);

  // The widget at a point that does something, or null. `greyed`: also one that cannot be used now
  // but says why.
  static const MenuWidget* At(const std::vector<MenuWidget>& widgets, float x, float y,
                              bool greyed = false);
  // The option of a segmented button at `x`.
  static int OptionAt(const MenuWidget& widget, float x);
  // 0..1 along a slider at `x`.
  static float SliderAt(const MenuWidget& widget, float x);

  // Covers for the drawing, and what it found out.
  struct GamesDraw
  {
    // A game's composed cover, or null: none, or not yet.
    std::function<const FrameXr::Menu::GameIcon*(const FrameXr::Menu::GameEntry&)> get_cover;
    // Titles that are cut: the game's index, and how much too high it is.
    std::vector<std::pair<int, float>> cut_titles;
  };

  static void Draw(FrameXr::Menu::Kit* kit, FrameXr::Menu::Canvas* canvas,
                   const MenuState& state, const GetPicture& get_picture,
                   GamesDraw* games = nullptr);
};
}  // namespace VR::UI
