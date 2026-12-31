// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#ifdef ENABLE_VR

#include <array>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include <openxr/openxr.h>

#include "Common/CommonTypes.h"
#include "VideoCommon/VR/FrameUI/AchievementPopUp.h"
#include "VideoCommon/VR/FrameUI/Overlay.h"
#include "Common/VR/PadFilter.h"
#include "Core/HW/WiiUTouchpad.h"
#include "VideoCommon/VR/FrameUI/ScreenPlacement.h"
#include "VideoCommon/VR/FrameUI/Stats.h"
#include "VideoCommon/VR/FrameUI/VrMenu.h"
#include "VideoCommon/VR/FrameUI/beam.h"
#include "VideoCommon/VR/FrameUI/geometry.h"
#include "VideoCommon/VR/FrameUI/grab_rules.h"
#include "VideoCommon/VR/FrameUI/grid_focus.h"
#include "VideoCommon/VR/FrameUI/home_mirror.h"
#include "VideoCommon/VR/FrameUI/layer_slots.h"
#include "VideoCommon/VR/FrameUI/list_scroll.h"
#include "VideoCommon/VR/FrameUI/mouse.h"
#include "VideoCommon/VR/FrameUI/mouse_pointer.h"
#include "VideoCommon/VR/FrameUI/toast_corner.h"
#include "VideoCommon/VR/FrameUI/toast_fit.h"
#include "VideoCommon/VR/FrameUI/ui_canvas.h"
#include "VideoCommon/VR/FrameUI/gaze_dimmer.h"
#include "VideoCommon/VR/FrameUI/wrist_screen.h"

namespace VR
{
class OpenXRManager;
}

namespace VR::UI
{
// Goes on with the game in a flat window (Main's bottom button). Host thread.
void RequestSwitchToFlat();

// What is drawn over the game in the headset, and the controls that are the same in every game:
// the VR menu, the toasts, the stats, the pointer beams, moving the screen with a grip (PadFilter.h
// has the buttons). It lives on the XR pacing thread and keeps going when the game is paused or has drawn
// nothing yet. It never waits for another thread: what the rest of the emulator has to do is
// queued as host jobs.
// Black Frame Insertion's image: a square of this many pixels.
constexpr u32 BLACK_SIZE = 8;

class VrUi
{
public:
  using CreateOverlay = std::function<std::unique_ptr<Overlay>(u32 width, u32 height)>;

  // `manager` outlives this. Constructed and destroyed while the pacing thread is not running.
  VrUi(OpenXRManager* manager, CreateOverlay create_overlay, u32 max_layers);
  ~VrUi();
  VrUi(const VrUi&) = delete;
  VrUi& operator=(const VrUi&) = delete;

  struct Frame
  {
    s64 time_ns = 0;
    bool head_valid = false;
    FrameXr::Input::Posef head;
    // The game is on a screen in the room (Stereoscopic 3D, or the 2D screen), not around you.
    bool has_screen = false;
  };

  // No game (the VR home of a standalone headset): the menu stays open on the Games tab, and the
  // other tabs are not there. While the pacing thread is not running.
  void SetHome(bool home);

  // The mouse (mouse.h), before Update() and with the controllers as read: the ray that goes in the
  // place of a controller's.
  struct MouseRay
  {
    int hand = 1;
    FrameXr::Input::Posef aim;
    bool trigger = false;
    bool grip = false;
    float stick_y = 0.0f;
  };
  std::optional<MouseRay> UpdateMouse(const Frame& frame, const Controllers& controllers);

  // Once a frame with the controllers as read; leaves them as the game may see them.
  void Update(const Frame& frame, Controllers* controllers);
  // The controllers are the system's now (its menu, another app).
  void OnFocusLost();

  // Uploads, and lays out the layers to go over the game's. Not under the video handoff lock.
  // The pointers are good until the next call.
  void BuildLayers(XrSpace space, std::size_t game_layers,
                   std::vector<XrCompositionLayerBaseHeader*>* layers);
  // Background: Chroma Key. An opaque quad of one colour that fills the view, to go under every
  // other layer (`view_space` is the head's), or nothing. Before BuildLayers, which counts it with
  // the game's layers. Not under the video handoff lock; good until the next call.
  XrCompositionLayerBaseHeader* BuildBackdrop(XrSpace view_space);
  // Black Frame Insertion: an opaque black image for the screen's place, or XR_NULL_HANDLE until it
  // is ready. Not under the video handoff lock.
  XrSwapchain PrepareBlack();

  // Something is moving or can be pointed at: every refresh counts, whatever the game's pacing.
  bool IsActive() const;
  bool IsMenuOpen() const { return m_menu_open; }
  // Controllers without View: its combinations on Menu (PadFilter::SetMenuChords).
  void SetMenuChords(bool on)
  {
    m_filter.SetMenuChords(on);
    m_other_controllers = on;
  }
  // Both bumpers, View and Menu: VR or Flat. The Frame's controllers only (PadFilter::SetVrFlatChord).
  void SetVrFlatChord(bool on) { m_filter.SetVrFlatChord(on); }

  // Any thread: a message in the headset for `ms`. A newer one replaces it.
  static void PostToast(std::string text, u32 ms);
  // The same for the answer to a press, whose effect shows: in Stereoscopic 3D it is short, in the
  // screen's corner (toast_corner.h).
  static void PostBriefToast(std::string text);
  // What a press in the menu came to: also with Messages off.
  static void PostAnswer(std::string text);
  // The same for one of the emulator's own messages: shorter, and without its progress.
  static void PostEmulatorMessage(std::string_view message, u32 ms);

private:
  struct Beam
  {
    FrameXr::Vis::HandActivity activity;
    bool visible = false;
    bool dot = false;
    FrameXr::Input::Vec3f start;
    FrameXr::Input::Vec3f end;
  };

  enum class Hint
  {
    None,
    Grab,
    Stop,
  };

  struct SlotQuad
  {
    XrCompositionLayerQuad layer{XR_TYPE_COMPOSITION_LAYER_QUAD};
  };

  // ---- Update ----
  void UpdateGrips(const Controllers& controllers);
  void UpdateStats(const Frame& frame, const Controllers& controllers, float dt);
  // Where the In Front window is now: in the room, or beside the menu.
  FrameXr::Input::PanelQuad GetStatsQuad() const;
  void UpdateGrab(const Frame& frame, const Controllers& controllers, float dt);
  // Immersive: a grip held anywhere, then that hand's stick up or down, is World Scale.
  void UpdateWorldScale(const Frame& frame, const Controllers& controllers, float dt);
  void UpdateMenu(const Frame& frame, const Controllers& controllers, float dt);
  // A grip on the menu holds it; on a screen behind it, the menu steps aside while it is held.
  void UpdateMenuGrab(const Frame& frame, const Controllers& controllers);
  // The menu is open but away: a grip holds a screen.
  void UpdateAside(const Controllers& controllers);
  void EndAside();
  void StartMoveScreens();
  // Open and not away.
  bool MenuShown() const { return m_menu_open && m_aside == Aside::None; }
  // The VR home shows Boto VR's window (Common/VR/HomePanel.h) in place of the menu: placed, moved
  // and pointed at as the menu is.
  bool MirrorOn() const { return m_home && m_mirror_wanted; }
  void UpdateMirror(const Controllers& controllers);
  void UploadMirror();
  void UpdateBeams(const Frame& frame, const Controllers& controllers);
  void UpdateToasts(const Frame& frame);
  // Optimize's result, once it has one (Optimize.h).
  void ApplyOptimize();
  void HandleEvents(const PadEvents& events);

  void OpenMenu(const Frame& frame);
  void CloseMenu();
  void RefreshMenuState();
  // The update's state for the Games tab, and a toast for a failure (Core/SelfUpdate).
  void WatchUpdate();
  // The page a name, a password or a key is typed on.
  void StartTextEntry(TextPurpose purpose);
  void FinishTextEntry();
  void BrowseRomM(int console, int page, std::string search);
  void LeaveTextEntry();
  // What the game shows now, whatever the config has.
  void SetLiveSettings();
  void ChangeSetting(SettingId id, float value, bool save = true);
  // Menu Sounds: the press's.
  void PlayPressSound(const MenuWidget& widget);
  // The slider is let go: what it is at is kept.
  void EndDrag();
  bool HasPopup() const;
  void ClosePopup();
  void UseGlobalValues();
  void ActivateSetting(const MenuWidget& widget, int option);
  void ChooseOption(const SettingRow& row, int option);
  void StopScrolling();
  // What is on the controller's controls.
  void RequestBindings();
  void OpenEditControls();
  void ChooseController(int controller);
  // The game's own controls, or the ones of every game again.
  void SetPadScope(SettingScope scope);
  // An option of the Profile list.
  void ChoosePadProfile(int option);
  // Edit Controls waits for a press: the controllers are its own.
  void UpdateListening(const Controllers& controllers, float dt, bool on_cancel);
  void ChangeMod(const MenuWidget& widget);
  void Activate(const MenuWidget& widget, int option);
  void SetSlider(const MenuWidget& widget, float t);
  void UpdatePause();
  // Where the setting is, the game's own or everyone's, and saved.
  template <typename T>
  void SetFromShortcut(const Config::Info<T>& setting, T value);
  void SetFastForward(bool on);
  void SwitchMode();
  void LoadState(std::string path, std::string undo_label, s64 time);
  void RequestSaves();
  void RequestMods();
  // ---- The Games tab ----
  void UpdateGames(const FrameXr::Menu::Scrolling::Bar* bar, float dt);
  void ReadGames();
  void OpenGames();
  void PressGame(const std::string& path);
  void StartGame();
  // Where the D-Pad and the left stick are on the Games tab, instead of the beam.
  std::optional<std::pair<float, float>> UpdateFocus(const Controllers& controllers,
                                                     const FrameXr::Input::QuadHit& hit,
                                                     bool* options);
  void OpenFiles(FilePurpose purpose, std::string game);
  // A pack's edition drop-down: option of the item at pack.
  void ChooseEdition(int pack, int option);
  void ChooseModOption(int row, int option);
  void RequestFiles(std::string path);
  void ChooseGamesOption(MenuGames::Popup popup, int option);
  // Says when a download is done, the menu open or not.
  void WatchInstall();
  void ShowToast(std::string text, s64 duration_ns);
  void ShowBriefToast(std::string text);
  FrameXr::Vis::Toast::Placed GetToastCorner() const;
  void SaveScreenPlacement();
  // What a beam is on: the nearer of the two screens.
  struct Aimed
  {
    enum class At
    {
      Nothing,
      Main,
      Second,
    };
    At at = At::Nothing;
    FrameXr::Input::QuadHit hit;
  };
  Aimed AimAtScreens(const FrameXr::Input::Ray& ray) const;
  void UpdateDetached();
  void UpdateWristScreen(const Frame& frame, const Controllers& controllers);
  void UpdateGazeDim(const Frame& frame, float dt);
  void UpdateFoveation(const Frame& frame);
  void UpdateTouch(const Frame& frame, const Controllers& controllers);
  void EndTouch();
  void UpdateMouseDot(const Frame& frame, const Controllers& controllers);

  FrameXr::Input::PanelQuad GetMenuQuad() const;
  FrameXr::Input::Posef PlaceAhead(float distance, float drop) const;
  float NearerThanScreen(float distance) const;

  // ---- Layers ----
  void DrawToastRow(int row, const std::string& text);
  void DrawGrabHint();
  void UploadStats();
  void UploadPopUp();
  void AddQuad(FrameXr::LayerSlots::Group group, const Overlay& overlay,
               const FrameXr::Input::Posef& pose, float width, float height, XrRect2Di rect);

  // ---- The menu's drawing thread ----
  void DrawThread();
  void RequestMenuDraw();

  OpenXRManager* const m_manager;
  const CreateOverlay m_create_overlay;
  const u32 m_max_layers;

  std::unique_ptr<Overlay> m_art;
  std::unique_ptr<Overlay> m_toasts;
  std::unique_ptr<Overlay> m_menu_overlay;
  std::unique_ptr<Overlay> m_stats_overlay;  // from when they are first shown
  bool m_overlays_failed = false;
  bool m_menu_overlay_failed = false;
  bool m_stats_overlay_failed = false;
  // Chroma Key's colour, from when it is first on.
  std::unique_ptr<Overlay> m_backdrop;
  bool m_backdrop_failed = false;
  int m_backdrop_color = -1;
  std::unique_ptr<Overlay> m_black;
  bool m_black_failed = false;
  XrCompositionLayerQuad m_backdrop_layer{XR_TYPE_COMPOSITION_LAYER_QUAD};

  Frame m_frame;
  s64 m_last_time_ns = 0;

  PadFilter m_filter;
  std::array<Beam, 2> m_beams;

  // Moving the screen.
  int m_grab_hand = -1;
  bool m_grab_second = false;
  // Screen Layout: Wrist.
  FrameXr::Vis::WristScreen m_wrist_screen;
  FrameXr::GazeDimmer m_gaze_dimmer;
  s64 m_wrist_hand_seen_ns = 0;
  // The Secondary Screen's place or size, since they were saved.
  bool m_second_changed = false;
  // Screen Layout, and Detach Screens is on.
  std::optional<std::pair<int, bool>> m_seen_layout;
  // The hand whose trigger touches the Secondary Screen, or is being pulled for it.
  int m_touch_hand = -1;
  Aimed::At m_touched_screen = Aimed::At::Nothing;
  bool m_touching = false;
  std::array<bool, 2> m_trigger_down{};

  // The mouse.
  FrameXr::Input::MouseLogic m_mouse_logic;
  FrameXr::Input::MousePointer m_mouse_pointer;
  FrameXr::Input::MouseFrame m_mouse;
  WiiUPads::MouseCursor m_mouse_cursor;
  bool m_mouse_seen = false;
  bool m_mouse_owned = false;
  int m_mouse_hand = -1;  // the one whose place its ray has
  FrameXr::Input::MousePointer::Dot m_mouse_dot;
  Controllers m_own_controllers{};  // as read, without the ray
  std::unique_ptr<Overlay> m_mouse_ring;
  bool m_mouse_ring_failed = false;
  std::array<bool, 2> m_grip_down{};
  std::array<bool, 2> m_grip_pressed{};  // since the last frame
  int m_nudge = 0;
  int m_curve_step = 0;
  float m_curve = 0.0f;
  s64 m_nudge_at_ns = 0;
  ScreenGrab m_grab;
  GrabRules::ToastGate<int> m_size_toast;
  // World Scale in Immersive: the hand, its value, and when the config last had it.
  int m_scale_hand = -1;
  float m_world_scale = 1.0f;
  bool m_world_changed = false;
  s64 m_world_written_ns = 0;
  GrabRules::ToastGate<std::string> m_world_toast;

  // The stats.
  enum class StatsPicture
  {
    None,
    Front,
    Wrist,
  };
  bool m_stats_on = false;
  bool m_stats_on_wrist = false;
  bool m_stats_to_place = true;
  bool m_stats_front = false;  // In Front, to be shown now
  bool m_stats_beside = false;  // In Front, beside the menu while it is open
  bool m_stats_wrist = false;  // the wrist is turned to the face
  bool m_stats_shown = false;  // In Front, as drawn last
  int m_stats_hand = -1;
  s64 m_recenter_seen = 0;
  StatsWindow m_stats_window;
  FrameXr::Input::Posef m_wrist_pose;
  // What was asked to be drawn, what is on its way to the overlay, and what that shows.
  u32 m_stats_serial = 0;
  StatsPicture m_stats_asked = StatsPicture::None;
  StatsPicture m_stats_queued = StatsPicture::None;
  StatsPicture m_stats_image = StatsPicture::None;
  bool m_stats_waiting = false;

  // The menu.
  bool m_menu_open = false;
  bool m_home = false;
  // Open, but away while a screen is held.
  enum class Aside
  {
    None,
    ByGrip,  // a grip on a screen behind it, until let go
    ByRow,   // Move Screens (controllers whose grips are bumpers in a game), until B or Menu
  };
  Aside m_aside = Aside::None;
  // The hand that holds the menu (-1: none), and where the menu is in its aim space.
  int m_menu_grab_hand = -1;
  FrameXr::Input::Vec3f m_menu_grab_local;
  // Both grips let go since it opened: one held then grabs nothing.
  bool m_menu_grips_free = false;
  // Not the Frame's: their grips are the bumpers in a game (ControllerScheme.h).
  bool m_other_controllers = false;
  bool m_menu_armed = false;  // everything let go since it opened
  MenuState m_menu;
  std::vector<MenuWidget> m_widgets;
  FrameXr::Input::Posef m_menu_pose;
  FrameXr::Input::Posef m_menu_placed_pose;
  bool m_mirror_wanted = false;
  HomeMirror m_mirror{[](const HomeMirror::Event& event) { Common::VR::HomePanel::Send(event); }};
  std::unique_ptr<Overlay> m_mirror_overlay;
  bool m_mirror_failed = false;
  std::shared_ptr<const Common::VR::HomePanelImage> m_mirror_image;
  float m_mirror_aspect = 9.0f / 16.0f;
  float m_mirror_scale = 1.0f;
  float m_menu_scale = 1.0f;
  u32 m_games_seen = 0;  // of what is published
  std::string m_game_pointed;
  float m_game_pointed_s = 0.0f;
  int m_menu_hand = 1;
  bool m_press_down = false;
  FrameXr::Menu::Focus::GridFocus m_focus;
  FrameXr::Menu::Focus::DirRepeat m_focus_dir;
  // Off the grid: what it is on.
  std::pair<MenuItem, int> m_focus_on{MenuItem::None, 0};
  // Where the beam was.
  std::optional<std::pair<float, float>> m_focus_beam;
  bool m_focus_options_down = false;
  MenuItem m_press_item = MenuItem::None;
  int m_press_index = 0;
  std::optional<MenuWidget> m_drag;
  bool m_drag_changed = false;
  PadEdit m_edit;
  PadTable m_bindings_table;
  // Of the mappings they are of.
  u32 m_mappings_seen = 0;
  bool m_notice_asked = false;
  s64 m_rest_since_ns = 0;
  s64 m_hover_sound_ns = 0;
  // Counts the menu's changes of settings.
  u32 m_settings_serial = 0;
  FrameXr::Menu::Scrolling::StickScroll m_stick_scroll;
  FrameXr::Menu::Scrolling::BarPress m_bar_press;
  FrameXr::Menu::Scrolling::DragScroll m_list_drag;
  bool m_back_down = false;
  s64 m_last_refresh_ns = 0;
  s64 m_pause_after_ns = 0;
  bool m_pause_wanted = false;
  bool m_fast_forward = false;

  // Toasts: row 0 the message, row 1 the hint.
  frame_xr::ui::Canvas m_toast_canvas;
  std::array<FrameXr::ToastFit::Box, 2> m_toast_boxes;
  s64 m_toast_until_ns = 0;
  FrameXr::Input::Posef m_toast_pose;
  float m_toast_scale = 1.0f;
  bool m_toast_corner = false;
  Hint m_hint = Hint::None;
  Hint m_hint_drawn = Hint::None;
  bool m_toasts_dirty = false;

  // Layers, kept for xrEndFrame.
  FrameXr::LayerSlots::Map<SlotQuad> m_slots;
  std::vector<FrameXr::LayerSlots::Map<SlotQuad>::Out> m_slot_layers;
  std::vector<XrCompositionLayerQuad> m_layers;

  bool m_watch_install = false;
  s64 m_last_watch_ns = 0;


  // RetroAchievements. The drawn one changes hands under m_draw_mutex.
  AchievementPopUp m_popup;
  std::unique_ptr<Overlay> m_popup_overlay;
  bool m_popup_failed = false;
  std::optional<std::pair<s64, bool>> m_popup_request;  // when, and whether the menu is open
  std::vector<u32> m_popup_drawn;
  std::vector<u32> m_popup_upload;
  AchievementPopUp::Picture m_popup_drawn_picture;
  AchievementPopUp::Picture m_popup_queued;   // uploading
  AchievementPopUp::Picture m_popup_picture;  // on the overlay
  bool m_popup_ready = false;

  std::thread m_draw_thread;
  std::mutex m_draw_mutex;
  std::condition_variable m_draw_cv;
  bool m_draw_exit = false;
  std::optional<MenuState> m_draw_request;
  bool m_saves_request = false;
  std::optional<int> m_mods_request;
  u32 m_mods_serial = 0;  // GameMods::GetSerial when the list was asked for
  std::optional<std::pair<std::string, FilePurpose>> m_files_request;
  std::optional<FileListing> m_files;
  std::optional<std::pair<int, std::vector<GameMods::Item>>> m_mods;
  std::optional<MenuSaves> m_saves;
  std::optional<std::pair<Perf::Stats, StatsPicture>> m_stats_request;
  std::vector<u32> m_stats_drawn;
  StatsPicture m_stats_drawn_picture = StatsPicture::None;  // None: taken
  u32 m_stats_drawn_serial = 0;
  std::vector<u32> m_drawn;
  // The titles that are cut, of the list as drawn.
  std::vector<std::pair<std::string, float>> m_cut_titles;
  bool m_drawn_ready = false;
  // The pacing thread's: what it uploads.
  std::vector<u32> m_menu_upload;
  std::vector<u32> m_stats_upload;
  std::optional<MenuState> m_last_drawn;
};
}  // namespace VR::UI

#endif  // ENABLE_VR
