module ModKeybindsMenu

import Codeware.UI.*

// Search and filters on the Key Bindings tab, one row above the list:
//   [Z/L3] ALL  CONFLICTS (8 KEYS)  UNBOUND (4)                       [search box]
// The tabs filter the list; a click picks one, the key in front of them steps to the next. The search
// box matches an entry's name and its section (a mod's name, or Movement, Combat...). A single
// character, or a key's name such as "Space" or "LB", finds the entries on that key, combinations
// with it included. On a controller the box gives way to two hints: Find button (a popup waits for
// a button or combination, see Popup.reds) and Next section (R3 scrolls to the next section).
// All of it lives on the menu and is gone when it closes. While the box takes text, or the Find popup
// is up, the menu's keys do nothing.

@addField(SettingsMainGameController)
private let m_modKeybindsSearchInput: ref<HubTextInput>;

@addField(SettingsMainGameController)
private let m_modKeybindsSearchBox: ref<inkCanvas>;

@addField(SettingsMainGameController)
private let m_modKeybindsSearchText: String;

@addField(SettingsMainGameController)
private let m_modKeybindsFilter: Int32; // 0 all, 1 conflicts, 2 unbound

@addField(SettingsMainGameController)
private let m_modKeybindsEndTyping: Bool;

@addField(SettingsMainGameController)
private let m_modKeybindsOverBox: Bool; // the mouse is over the search box

@addField(SettingsMainGameController)
private let m_modKeybindsFilterBar: ref<inkHorizontalPanel>;

@addField(SettingsMainGameController)
private let m_modKeybindsFilterHint: wref<ButtonHints>;

@addField(SettingsMainGameController)
private let m_modKeybindsPadSlot: ref<inkCanvas>;

@addField(SettingsMainGameController)
private let m_modKeybindsPadHints: wref<ButtonHints>;

@addField(SettingsMainGameController)
private let m_modKeybindsConflictCount: Int32;

@addField(SettingsMainGameController)
private let m_modKeybindsUnboundCount: Int32;

@addField(SettingsMainGameController)
private let m_modKeybindsSection: Int32; // the section the last Next section jumped to

@addField(SettingsMainGameController)
private let m_modKeybindsFindToken: ref<inkGameNotificationToken>;

// What the entries and the Find popup need from the menu: whether the box takes text or Find waits,
// the menu itself, the device Find listens to, and the key or combination it found.
public class ModKeybindsSearchState extends ScriptableService {
  public let typing: Bool;
  public let finding: Bool;
  public let findPad: Bool;
  public let found: String;
  public let menu: wref<SettingsMainGameController>;

  public static func Get() -> ref<ModKeybindsSearchState> {
    return GameInstance.GetScriptableServiceContainer().GetService(n"ModKeybindsMenu.ModKeybindsSearchState") as ModKeybindsSearchState;
  }
}

@wrapMethod(SettingsMainGameController)
protected cb func OnInitialize() -> Bool {
  let state = ModKeybindsSearchState.Get();
  state.typing = false;
  state.finding = false;
  state.found = "";
  state.menu = this;
  this.m_modKeybindsSection = -1;
  let result = wrappedMethod();
  this.ModKeybindsCreateSearch();
  return result;
}

@wrapMethod(SettingsMainGameController)
protected cb func OnUninitialize() -> Bool {
  let state = ModKeybindsSearchState.Get();
  state.typing = false;
  state.finding = false;
  state.menu = null;
  return wrappedMethod();
}

// ---- Widgets ------------------------------------------------------------------------------------
// Laid out against the list, which is centered and 1932 wide (at 3840): its left edge is -966 from
// the center, its right edge +966.

@addMethod(SettingsMainGameController)
private func ModKeybindsCreateSearch() -> Void {
  let root = this.GetRootCompoundWidget();
  if !IsDefined(root) || IsDefined(this.m_modKeybindsSearchInput) {
    return;
  }
  this.ModKeybindsCreateFilterBar(root);

  let box = new inkCanvas();
  box.SetName(n"modKeybindsSearchBox");
  box.SetSize(new Vector2(600.0, 80.0));
  box.SetAnchor(inkEAnchor.TopCenter);
  box.SetAnchorPoint(new Vector2(0.0, 0.0));
  box.SetMargin(new inkMargin(366.0, 236.0, 0.0, 0.0));
  box.SetInteractive(true);
  box.SetVisible(false);
  box.Reparent(root, -1);
  let input = HubTextInput.Create();
  input.SetName(n"modKeybindsSearchInput");
  input.SetDefaultText(GetLocalizedTextByKey(n"UI-Modio-FiltersSorting-Search"));
  input.SetMaxLength(40);
  input.SetWidth(600.0);
  input.RegisterToCallback(n"OnInput", this, n"OnModKeybindsSearchInput");
  input.Reparent(box);
  // Typed text white (the placeholder is the same text at low opacity, so it shows grey); Codeware's
  // default is the menu red.
  let typed = ModKeybindsFindText(input.GetRootWidget(), n"text");
  if IsDefined(typed) {
    typed.BindProperty(n"tintColor", n"MainColors.White");
  }
  let w = input.GetRootWidget();
  if IsDefined(w) {
    w.SetInteractive(true);
    w.RegisterToCallback(n"OnInputKey", this, n"OnModKeybindsSearchKey");
    w.RegisterToCallback(n"OnRelease", this, n"OnModKeybindsSearchClick");
    w.RegisterToCallback(n"OnFocusLost", this, n"OnModKeybindsSearchFocusLost");
    w.RegisterToCallback(n"OnHoverOver", this, n"OnModKeybindsSearchHoverOver");
    w.RegisterToCallback(n"OnHoverOut", this, n"OnModKeybindsSearchHoverOut");
  }
  this.m_modKeybindsSearchBox = box;
  this.m_modKeybindsSearchInput = input;

  // The controller's slot in the same place: the game's own hints for Find button and Next section.
  let slot = new inkCanvas();
  slot.SetName(n"modKeybindsPadSlot");
  slot.SetSize(new Vector2(600.0, 80.0));
  slot.SetAnchor(inkEAnchor.TopCenter);
  slot.SetAnchorPoint(new Vector2(0.0, 0.0));
  slot.SetMargin(new inkMargin(366.0, 236.0, 0.0, 0.0));
  slot.SetVisible(false);
  slot.Reparent(root, -1);
  let hints = this.SpawnFromExternal(slot, r"base\\gameplay\\gui\\common\\buttonhints.inkwidget", n"Root");
  if IsDefined(hints) {
    // The hint bar lays its hints out leftwards from its own left edge: placed so they end at the
    // list's right edge.
    hints.SetAnchor(inkEAnchor.TopLeft);
    hints.SetAnchorPoint(new Vector2(0.0, 0.0));
    hints.SetMargin(new inkMargin(614.0, 64.0, 0.0, 0.0));
    this.m_modKeybindsPadHints = hints.GetController() as ButtonHints;
  }
  this.m_modKeybindsPadSlot = slot;
}

// The tabs: text like the menu's own tabs, the one in use in cyan, counts in the side panel's small
// grey caps.
@addMethod(SettingsMainGameController)
private func ModKeybindsCreateFilterBar(root: ref<inkCompoundWidget>) -> Void {
  let bar = new inkHorizontalPanel();
  bar.SetName(n"modKeybindsFilterBar");
  bar.SetAnchor(inkEAnchor.TopCenter);
  bar.SetAnchorPoint(new Vector2(0.0, 0.0));
  bar.SetMargin(new inkMargin(-966.0, 240.0, 0.0, 0.0));
  bar.SetFitToContent(true);
  bar.SetChildMargin(new inkMargin(0.0, 0.0, 44.0, 0.0));
  bar.SetVisible(false);
  bar.Reparent(root, -1);
  let hintHolder = new inkCanvas();
  hintHolder.SetName(n"modKeybindsFilterKey");
  hintHolder.SetSize(new Vector2(40.0, 72.0));
  hintHolder.Reparent(bar);
  let hints = this.SpawnFromExternal(hintHolder, r"base\\gameplay\\gui\\common\\buttonhints.inkwidget", n"Root");
  if IsDefined(hints) {
    hints.SetAnchor(inkEAnchor.TopLeft);
    hints.SetAnchorPoint(new Vector2(0.0, 0.0));
    // The hint bar's own layout sits it above its holder: moved down level with the tabs.
    hints.SetMargin(new inkMargin(65.0, 64.0, 0.0, 0.0));
    this.m_modKeybindsFilterHint = hints.GetController() as ButtonHints;
  }
  this.ModKeybindsFilterTab(bar, n"modKeybindsFilter0", GetLocalizedTextByKey(n"UI-Filters-AllItems"));
  this.ModKeybindsFilterTab(bar, n"modKeybindsFilter1", GetLocalizedTextByKey(n"Gameplay-Scanning-NPC-Warning"));
  this.ModKeybindsFilterTab(bar, n"modKeybindsFilter2", GetLocalizedTextByKey(n"UI-ResourceExports-None"));
  this.m_modKeybindsFilterBar = bar;
}

@addMethod(SettingsMainGameController)
private func ModKeybindsFilterTab(bar: ref<inkHorizontalPanel>, name: CName, label: String) -> Void {
  let tab = new inkHorizontalPanel();
  tab.SetName(name);
  tab.SetFitToContent(true);
  tab.SetVAlign(inkEVerticalAlign.Center);
  tab.SetChildMargin(new inkMargin(0.0, 0.0, 12.0, 0.0));
  tab.SetInteractive(true);
  let text = new inkText();
  text.SetName(n"label");
  text.SetFontFamily("base\\gameplay\\gui\\fonts\\raj\\raj.inkfontfamily", n"Semi-Bold");
  text.SetFontSize(44);
  text.SetLetterCase(textLetterCase.UpperCase);
  text.SetStyle(r"base\\gameplay\\gui\\common\\main_colors.inkstyle");
  text.SetFitToContent(true);
  text.SetVAlign(inkEVerticalAlign.Center);
  text.SetText(label);
  text.Reparent(tab);
  let count = new inkText();
  count.SetName(n"count");
  count.SetFontFamily("base\\gameplay\\gui\\fonts\\raj\\raj.inkfontfamily", n"Medium");
  count.SetFontSize(28);
  count.SetLetterCase(textLetterCase.UpperCase);
  count.SetStyle(r"base\\gameplay\\gui\\common\\main_colors.inkstyle");
  count.BindProperty(n"tintColor", n"MainColors.Grey");
  count.SetFitToContent(true);
  count.SetVAlign(inkEVerticalAlign.Center);
  count.SetMargin(new inkMargin(0.0, 6.0, 0.0, 0.0));
  count.Reparent(tab);
  tab.RegisterToCallback(n"OnRelease", this, n"OnModKeybindsFilterClick");
  tab.RegisterToCallback(n"OnHoverOver", this, n"OnModKeybindsFilterHover");
  tab.RegisterToCallback(n"OnHoverOut", this, n"OnModKeybindsFilterHoverOut");
  tab.Reparent(bar);
}

// Tab colors, counts, and which slot shows (box on keyboard and mouse, hints on a controller).
@addMethod(SettingsMainGameController)
private func ModKeybindsDrawFilters() -> Void {
  if !IsDefined(this.m_modKeybindsFilterBar) {
    return;
  }
  let i = 0;
  while i < 3 {
    let tab = this.m_modKeybindsFilterBar.GetWidget(StringToName("modKeybindsFilter" + IntToString(i))) as inkCompoundWidget;
    if IsDefined(tab) {
      tab.GetWidget(n"label").BindProperty(n"tintColor", i == this.m_modKeybindsFilter ? n"MainColors.Blue" : n"MainColors.Red");
      let count = tab.GetWidget(n"count") as inkText;
      if i == 1 {
        let n = this.m_modKeybindsConflictCount;
        count.SetText("(" + IntToString(n) + ")");
      } else {
        if i == 2 {
          count.SetText("(" + IntToString(this.m_modKeybindsUnboundCount) + ")");
        } else {
          count.SetText("");
        }
      }
    }
    i += 1;
  }
  if IsDefined(this.m_modKeybindsFilterHint) {
    this.m_modKeybindsFilterHint.ClearButtonHints();
    this.m_modKeybindsFilterHint.AddButtonHint(n"brightness_settings", "");
  }
  if IsDefined(this.m_modKeybindsPadHints) {
    this.m_modKeybindsPadHints.ClearButtonHints();
    // A hint added later shows left of the ones before it.
    this.m_modKeybindsPadHints.AddButtonHint(n"thumb_press_right", GetLocalizedTextByKey(n"UI-ResourceExports-Next"));
    this.m_modKeybindsPadHints.AddButtonHint(n"edit_safezones", StrLen(this.m_modKeybindsSearchText) > 0 ? GetLocalizedTextByKey(n"Gameplay-Devices-Interactions-Clear") + " " + this.m_modKeybindsSearchText : GetLocalizedTextByKey(n"UI-Modio-InputHints-Search"));
  }
}

// Shown on Key Bindings only: the tabs on both devices, the box or the controller's hints.
@addMethod(SettingsMainGameController)
private func ModKeybindsShowSearch(visible: Bool) -> Void {
  let pad = this.m_modKeybindsPadMode;
  if IsDefined(this.m_modKeybindsFilterBar) {
    this.m_modKeybindsFilterBar.SetVisible(visible);
  }
  if IsDefined(this.m_modKeybindsSearchBox) {
    this.m_modKeybindsSearchBox.SetVisible(visible && !pad);
  }
  if IsDefined(this.m_modKeybindsPadSlot) {
    this.m_modKeybindsPadSlot.SetVisible(visible && pad);
  }
  if !visible || pad {
    this.ModKeybindsStopTyping();
  }
}

@addMethod(SettingsMainGameController)
protected cb func OnModKeybindsFilterClick(e: ref<inkPointerEvent>) -> Bool {
  if !e.IsAction(n"click") || ModKeybindsSearchState.Get().finding || this.ModKeybindsListening() {
    return false;
  }
  let name = NameToString(e.GetCurrentTarget().GetName());
  let pick = StringToInt(StrRight(name, 1));
  this.ModKeybindsStopTyping();
  if pick != this.m_modKeybindsFilter {
    this.m_modKeybindsFilter = pick;
    this.ModKeybindsRefreshList();
  }
  return true;
}

@addMethod(SettingsMainGameController)
protected cb func OnModKeybindsFilterHover(e: ref<inkPointerEvent>) -> Bool {
  let tab = e.GetCurrentTarget() as inkCompoundWidget;
  if IsDefined(tab) {
    tab.GetWidget(n"label").BindProperty(n"tintColor", n"MainColors.Blue");
  }
  return false;
}

@addMethod(SettingsMainGameController)
protected cb func OnModKeybindsFilterHoverOut(e: ref<inkPointerEvent>) -> Bool {
  this.ModKeybindsDrawFilters();
  return false;
}

// ---- Typing -------------------------------------------------------------------------------------

@addMethod(SettingsMainGameController)
private func ModKeybindsTyping() -> Bool {
  return IsDefined(this.m_modKeybindsSearchInput) && ModKeybindsSearchState.Get().typing;
}

@addMethod(SettingsMainGameController)
private func ModKeybindsStopTyping() -> Void {
  this.m_modKeybindsEndTyping = false;
  if ModKeybindsSearchState.Get().typing {
    ModKeybindsSearchState.Get().typing = false;
    this.RequestSetFocus(null);
  }
}

@addMethod(SettingsMainGameController)
protected cb func OnModKeybindsSearchClick(e: ref<inkPointerEvent>) -> Bool {
  // Enter's release reaches the box as a click too: only a click while not typing starts it.
  let state = ModKeybindsSearchState.Get();
  if e.IsAction(n"click") && !state.finding && !state.typing {
    this.m_modKeybindsEndTyping = false;
    state.typing = true;
    this.RequestSetFocus(this.m_modKeybindsSearchInput.GetRootWidget());
  }
  return true;
}

@addMethod(SettingsMainGameController)
protected cb func OnModKeybindsSearchFocusLost(e: ref<inkEvent>) -> Bool {
  ModKeybindsSearchState.Get().typing = false;
  return false;
}

// Enter ends typing on its release (OnButtonRelease), after the entries ignored it: the release would
// otherwise start binding the entry under the mouse. Escape is the menu's Back (see OnBack).
@addMethod(SettingsMainGameController)
protected cb func OnModKeybindsSearchKey(e: ref<inkKeyInputEvent>) -> Bool {
  if !Equals(e.GetAction(), EInputAction.IACT_Press) {
    return false;
  }
  let key = e.GetKey();
  if Equals(key, EInputKey.IK_Enter) {
    this.m_modKeybindsEndTyping = true;
    return false;
  }
  return false;
}

@addMethod(SettingsMainGameController)
protected cb func OnModKeybindsSearchInput(w: wref<inkWidget>) -> Bool {
  let text = this.m_modKeybindsSearchInput.GetText();
  if NotEquals(text, this.m_modKeybindsSearchText) {
    this.m_modKeybindsSearchText = text;
    this.ModKeybindsRefreshList();
  }
  return true;
}

@addMethod(SettingsMainGameController)
private func ModKeybindsRefreshList() -> Void {
  if this.ModKeybindsOnKeyBindings() && !this.ModKeybindsListening() {
    this.PopulateCategorySettingsOptions(-1);
    // The controller's selection stays where it was: it goes to the first entry of the new list once
    // that is laid out.
    if this.m_modKeybindsPadMode {
      this.QueueEvent(new ModKeybindsSelectFirstEvent());
    }
  }
  this.ModKeybindsDrawFilters();
  this.ModKeybindsSearchHints(this.ModKeybindsOnKeyBindings());
}

public class ModKeybindsSelectFirstEvent extends Event {}

@addMethod(SettingsMainGameController)
protected cb func OnModKeybindsSelectFirst(e: ref<ModKeybindsSelectFirstEvent>) -> Bool {
  let list = inkWidgetRef.Get(this.m_settingsOptionsList) as inkCompoundWidget;
  let scroll = inkWidgetRef.GetController(this.m_scrollPanel) as inkScrollController;
  if !IsDefined(list) || !this.m_modKeybindsPadMode {
    return false;
  }
  if IsDefined(scroll) {
    scroll.SetScrollPosition(0.0);
  }
  let i = 0;
  while i < list.GetNumChildren() {
    let w = list.GetWidgetByIndex(i);
    if IsDefined(w.GetController() as SettingsSelectorController) {
      this.SetCursorOverWidget(w, 0.0, true);
      return true;
    }
    i += 1;
  }
  return true;
}

@addMethod(SettingsMainGameController)
public func ModKeybindsSetSearch(text: String) -> Void {
  this.m_modKeybindsSearchText = text;
  if IsDefined(this.m_modKeybindsSearchInput) {
    this.m_modKeybindsSearchInput.SetText(text);
  }
  this.ModKeybindsRefreshList();
}

// ---- Menu keys ----------------------------------------------------------------------------------

// Escape while typing leaves the box, not the menu. While Find waits, Back belongs to its popup.
@wrapMethod(SettingsMainGameController)
protected cb func OnBack(userData: ref<IScriptable>) -> Bool {
  if ModKeybindsSearchState.Get().finding {
    return true;
  }
  if this.ModKeybindsTyping() {
    this.ModKeybindsStopTyping();
    return true;
  }
  return wrappedMethod(userData);
}

// The menu's keys: nothing while typing or while Find waits. On Key Bindings: the filter key steps
// through the tabs; on a controller Find button and Next section.
@wrapMethod(SettingsMainGameController)
protected cb func OnButtonRelease(evt: ref<inkPointerEvent>) -> Bool {
  if this.ModKeybindsTyping() {
    // Enter, or a click outside the box, ends typing; the entries ignored this release.
    if evt.IsAction(n"click") && (this.m_modKeybindsEndTyping || !this.m_modKeybindsOverBox) {
      this.ModKeybindsStopTyping();
    }
    return false;
  }
  if ModKeybindsSearchState.Get().finding {
    return false;
  }
  if this.ModKeybindsOnKeyBindings() && !this.ModKeybindsListening() {
    if evt.IsAction(n"brightness_settings") {
      this.m_modKeybindsFilter = (this.m_modKeybindsFilter + 1) % 3;
      this.ModKeybindsRefreshList();
      return true;
    }
    if this.m_modKeybindsPadMode && evt.IsAction(n"edit_safezones") {
      if StrLen(this.m_modKeybindsSearchText) > 0 {
        this.ModKeybindsSetSearch("");
      } else {
        this.ModKeybindsOpenFind();
      }
      return true;
    }
    if this.m_modKeybindsPadMode && evt.IsAction(n"thumb_press_right") {
      this.ModKeybindsNextSection();
      return true;
    }
  }
  return wrappedMethod(evt);
}

// ---- Next section (controller) --------------------------------------------------------------------

// Scrolls the next section's header to the top of the list and puts the selection on its first entry.
@addMethod(SettingsMainGameController)
private func ModKeybindsNextSection() -> Void {
  let list = inkWidgetRef.Get(this.m_settingsOptionsList) as inkCompoundWidget;
  let scroll = inkWidgetRef.GetController(this.m_scrollPanel) as inkScrollController;
  if !IsDefined(list) || !IsDefined(scroll) {
    return;
  }
  let headers: array<Int32>;
  let i = 0;
  while i < list.GetNumChildren() {
    if IsDefined(list.GetWidgetByIndex(i).GetController() as SettingsCategoryController) {
      ArrayPush(headers, i);
    }
    i += 1;
  }
  if ArraySize(headers) == 0 {
    return;
  }
  this.m_modKeybindsSection = (this.m_modKeybindsSection + 1) % ArraySize(headers);
  let at = headers[this.m_modKeybindsSection];
  // From the bottom, the smallest scroll that shows the header puts it at the top.
  scroll.SetScrollPosition(1.0);
  scroll.EnsureVisible(list.GetWidgetByIndex(at));
  if at + 1 < list.GetNumChildren() {
    this.SetCursorOverWidget(list.GetWidgetByIndex(at + 1), 0.0, true);
  }
}

// ---- Find button (controller) ---------------------------------------------------------------------

// The game's message popup, with a live row of the buttons held (Popup.reds). It closes itself once
// they are released; the buttons become the search a frame later.
@addMethod(SettingsMainGameController)
private func ModKeybindsOpenFind() -> Void {
  if IsDefined(this.m_modKeybindsFindToken) {
    return;
  }
  let state = ModKeybindsSearchState.Get();
  state.finding = true;
  state.findPad = this.m_modKeybindsPadMode;
  state.found = "";
  // The game's message popup, without its cursor: on a controller that is a square left on screen,
  // and nothing in this popup is pointed at.
  let data = new GenericMessageNotificationData();
  data.notificationName = n"base\\gameplay\\gui\\widgets\\notifications\\generic_fullscreen_message_notification.inkwidget";
  data.isBlocking = true;
  data.useCursor = false;
  data.queueName = n"modal_popup";
  data.title = GetLocalizedTextByKey(n"UI-Settings-KeyBindings");
  data.message = GetLocalizedTextByKey(n"UI-Settings-ButtonMappings-Misc-KeyBind");
  data.type = GenericMessageNotificationType.Cancel;
  this.m_modKeybindsFindToken = this.ShowGameNotification(data);
  this.m_modKeybindsFindToken.RegisterListener(this, n"OnModKeybindsFindClosed");
}

@addMethod(SettingsMainGameController)
protected cb func OnModKeybindsFindClosed(data: ref<inkGameNotificationData>) -> Bool {
  this.m_modKeybindsFindToken = null;
  let state = ModKeybindsSearchState.Get();
  let found = state.found;
  state.found = "";
  if StrLen(found) > 0 {
    // finding stays on until the search is set: the list is built again a frame later.
    this.ModKeybindsQueueFound(found);
  } else {
    state.finding = false;
  }
  return true;
}

// An icon tag for a key, as the menu's key boxes draw it.
@addMethod(SettingsMainGameController)
public func ModKeybindsKeyTag(key: CName) -> String {
  let vars = this.ModKeybindsKeyVars();
  if ArraySize(vars) == 0 {
    return ModKeybindsMenu_KeyText(key);
  }
  return SettingsSelectorControllerKeyBinding.PrepareInputTag(key, vars[0].GetGroup().GetName(), vars[0].GetName());
}

public class ModKeybindsFoundEvent extends Event {}

@addField(SettingsMainGameController)
private let m_modKeybindsFoundText: String;

@addMethod(SettingsMainGameController)
public func ModKeybindsQueueFound(text: String) -> Void {
  this.m_modKeybindsFoundText = text;
  this.QueueEvent(new ModKeybindsFoundEvent());
}

@addMethod(SettingsMainGameController)
protected cb func OnModKeybindsFound(e: ref<ModKeybindsFoundEvent>) -> Bool {
  ModKeybindsSearchState.Get().finding = false;
  this.ModKeybindsSetSearch(this.m_modKeybindsFoundText);
  return true;
}

// The bottom hints keep Unbind, Restore Defaults and Close; the search's own keys sit in its row.
@addMethod(SettingsMainGameController)
private func ModKeybindsSearchHints(keyBindings: Bool) -> Void {
  if !IsDefined(this.m_buttonHintsController) {
    return;
  }
  if IsDefined(this.m_buttonHintsController.RemoveItem(n"brightness_settings")) {
    this.m_buttonHintsController.RemoveButtonHint(n"brightness_settings");
  }
  if IsDefined(this.m_buttonHintsController.RemoveItem(n"edit_safezones")) {
    this.m_buttonHintsController.RemoveButtonHint(n"edit_safezones");
  }
}

// ---- Filtering ----------------------------------------------------------------------------------

// An empty list says why.
@addMethod(SettingsMainGameController)
private func ModKeybindsNoMatches(shown: SettingsCategory) -> Void {
  this.m_modKeybindsSection = -1;
  if ArraySize(shown.options) > 0 || ArraySize(shown.subcategories) > 0 {
    return;
  }
  if StrLen(this.m_modKeybindsSearchText) == 0 && this.m_modKeybindsFilter == 0 {
    return;
  }
  let list = inkWidgetRef.Get(this.m_settingsOptionsList) as inkCompoundWidget;
  if !IsDefined(list) {
    return;
  }
  let text = new inkText();
  text.SetName(n"modKeybindsNoMatches");
  text.SetFontFamily("base\\gameplay\\gui\\fonts\\raj\\raj.inkfontfamily", n"Medium");
  text.SetFontSize(38);
  text.SetStyle(r"base\\gameplay\\gui\\common\\main_colors.inkstyle");
  text.BindProperty(n"tintColor", n"MainColors.Red");
  text.SetFitToContent(true);
  text.SetMargin(new inkMargin(20.0, 30.0, 0.0, 0.0));
  text.SetText(GetLocalizedTextByKey(n"UI-ResourceExports-None"));
  text.Reparent(list);
}

// The entries the search and filter keep, called with the tab's entries for the device in view.
// Also counts that device's conflicting keys and unbound entries for the tabs.
@addMethod(SettingsMainGameController)
private func ModKeybindsSearchFilter(category: SettingsCategory) -> SettingsCategory {
  this.ModKeybindsCheckConflicts();
  this.m_modKeybindsConflictCount = ArraySize(this.m_modKeybindsPanelKeys);
  this.m_modKeybindsUnboundCount = this.ModKeybindsCountUnbound(category);
  this.ModKeybindsDrawFilters();
  let query = StrLower(this.m_modKeybindsSearchText);
  if StrLen(query) == 0 && this.m_modKeybindsFilter == 0 {
    return category;
  }
  // A key search for one character, or for a key name an entry in view has.
  let byKey = StrLen(query) == 1 || (StrLen(query) > 1 && this.ModKeybindsAnyOnKey(category, query));
  return this.ModKeybindsKeep(category, query, byKey, false);
}

@addMethod(SettingsMainGameController)
private func ModKeybindsCountUnbound(category: SettingsCategory) -> Int32 {
  let n = 0;
  for option in category.options {
    let v = option as ConfigVarName;
    if IsDefined(v) && ModKeybindsIsUnbound(v) {
      n += 1;
    }
  }
  for sub in category.subcategories {
    n += this.ModKeybindsCountUnbound(sub);
  }
  return n;
}

@addMethod(SettingsMainGameController)
private func ModKeybindsAnyOnKey(category: SettingsCategory, query: String) -> Bool {
  for option in category.options {
    if ModKeybindsOnKey(option as ConfigVarName, query) {
      return true;
    }
  }
  for sub in category.subcategories {
    if this.ModKeybindsAnyOnKey(sub, query) {
      return true;
    }
  }
  return false;
}

@addMethod(SettingsMainGameController)
private func ModKeybindsKeep(category: SettingsCategory, query: String, byKey: Bool, sectionHit: Bool) -> SettingsCategory {
  let out = category;
  let label = GetLocalizedTextByKey(category.label);
  if StrLen(label) == 0 {
    label = NameToString(category.label);
  }
  let inSection = sectionHit || (!byKey && StrLen(query) > 0 && StrContains(StrLower(label), query));
  ArrayClear(out.options);
  for option in category.options {
    let v = option as ConfigVarName;
    if IsDefined(v) && this.ModKeybindsShown(v) {
      if StrLen(query) == 0 || inSection
        || (byKey && ModKeybindsOnKey(v, query))
        || (!byKey && StrContains(StrLower(ModKeybindsEntryLabel(v, false)), query))
        || (!byKey && ModKeybindsKeyHas(v, query)) {
        ArrayPush(out.options, option);
      }
    }
  }
  ArrayClear(out.subcategories);
  for sub in category.subcategories {
    let kept = this.ModKeybindsKeep(sub, query, byKey, inSection);
    if ArraySize(kept.options) > 0 || ArraySize(kept.subcategories) > 0 {
      ArrayPush(out.subcategories, kept);
    }
  }
  return out;
}

// The filter: all, conflicts only, unbound only.
@addMethod(SettingsMainGameController)
private func ModKeybindsShown(v: ref<ConfigVarName>) -> Bool {
  if this.m_modKeybindsFilter == 1 {
    return ArrayContains(this.m_modKeybindsConflictNames, v.GetName())
      && Equals(StrBeginsWith(NameToString(v.GetValue()), "IK_Pad"), this.m_modKeybindsPadMode);
  }
  if this.m_modKeybindsFilter == 2 {
    return ModKeybindsIsUnbound(v);
  }
  return true;
}

private func ModKeybindsIsUnbound(v: ref<ConfigVarName>) -> Bool {
  let key = v.GetValue();
  return Equals(key, n"IK_None") || Equals(key, n"None") || !IsNameValid(key);
}

// True when the entry is on the key named (lower case): its key, a key of its combination, or the
// whole combination ("lb + a"). Spaces, dashes and underscores don't count, "left"/"right" before Shift,
// Ctrl and Alt match "l"/"r" ("l-shift", "left shift" find LShift), and "shift" alone finds either side.
private func ModKeybindsOnKey(v: ref<ConfigVarName>, query: String) -> Bool {
  if !IsDefined(v) || ModKeybindsIsUnbound(v) {
    return false;
  }
  let value = v.GetValue();
  // Native results go into a variable first: used inline the call doesn't run.
  let whole = ModKeybindsMenu_KeyText(value);
  if ModKeybindsKeyIs(whole, query) {
    return true;
  }
  let keys = ModKeybindsMenu_ComboKeys(value);
  for key in keys {
    let text = ModKeybindsMenu_KeyText(key);
    if ModKeybindsKeyIs(text, query) {
      return true;
    }
  }
  if ArraySize(keys) == 2 {
    let first = ModKeybindsMenu_KeyText(keys[0]);
    let second = ModKeybindsMenu_KeyText(keys[1]);
    // Two buttons may first be seen in one sample. Search for bindings that use both buttons.
    return ModKeybindsKeyIs(first + " + " + second, query) ||
      (StrBeginsWith(NameToString(keys[0]), "IK_Pad_") && ModKeybindsKeyIs(second + " + " + first, query));
  }
  return false;
}

private func ModKeybindsKeyIs(text: String, query: String) -> Bool {
  let a = ModKeybindsKeyForm(text);
  let q = ModKeybindsKeyForm(query);
  if StrLen(q) == 0 {
    return false;
  }
  if Equals(a, q) {
    return true;
  }
  // A modifier without a side: either side.
  if Equals(q, "shift") || Equals(q, "ctrl") || Equals(q, "alt") {
    return Equals(a, "l" + q) || Equals(a, "r" + q);
  }
  return false;
}

// Lower case, no spaces, dashes or underscores, modifiers as lshift, rctrl, alt.
private func ModKeybindsKeyForm(text: String) -> String {
  let s = StrLower(text);
  s = StrReplaceAll(s, " ", "");
  s = StrReplaceAll(s, "-", "");
  s = StrReplaceAll(s, "_", "");
  s = StrReplaceAll(s, "control", "ctrl");
  s = StrReplaceAll(s, "leftshift", "lshift");
  s = StrReplaceAll(s, "rightshift", "rshift");
  s = StrReplaceAll(s, "leftctrl", "lctrl");
  s = StrReplaceAll(s, "rightctrl", "rctrl");
  s = StrReplaceAll(s, "leftalt", "lalt");
  s = StrReplaceAll(s, "rightalt", "ralt");
  // PlayStation button names as the Xbox ones, so a search keeps its entries when the controller changes.
  s = StrReplaceAll(s, "cross", "a");
  s = StrReplaceAll(s, "circle", "b");
  s = StrReplaceAll(s, "square", "x");
  s = StrReplaceAll(s, "triangle", "y");
  s = StrReplaceAll(s, "l1", "lb");
  s = StrReplaceAll(s, "r1", "rb");
  s = StrReplaceAll(s, "l2", "lt");
  s = StrReplaceAll(s, "r2", "rt");
  s = StrReplaceAll(s, "l3", "ls");
  s = StrReplaceAll(s, "r3", "rs");
  s = StrReplaceAll(s, "options", "menu");
  s = StrReplaceAll(s, "touchpad", "view");
  return s;
}

// The first inkText named so under a widget, depth first.
private func ModKeybindsFindText(w: wref<inkWidget>, name: CName) -> wref<inkText> {
  let text = w as inkText;
  if IsDefined(text) && Equals(text.GetName(), name) {
    return text;
  }
  let parent = w as inkCompoundWidget;
  if IsDefined(parent) {
    let i = 0;
    while i < parent.GetNumChildren() {
      let found = ModKeybindsFindText(parent.GetWidgetByIndex(i), name);
      if IsDefined(found) {
        return found;
      }
      i += 1;
    }
  }
  return null;
}

@addMethod(SettingsMainGameController)
protected cb func OnModKeybindsSearchHoverOver(e: ref<inkPointerEvent>) -> Bool {
  this.m_modKeybindsOverBox = true;
  return false;
}

@addMethod(SettingsMainGameController)
protected cb func OnModKeybindsSearchHoverOut(e: ref<inkPointerEvent>) -> Bool {
  this.m_modKeybindsOverBox = false;
  return false;
}

// True when a key of the entry (its key, or a key of its combination) has the text: "shi" finds LShift
// and RShift, so an unfinished key name already shows its entries.
private func ModKeybindsKeyHas(v: ref<ConfigVarName>, query: String) -> Bool {
  if !IsDefined(v) || ModKeybindsIsUnbound(v) {
    return false;
  }
  let value = v.GetValue();
  // Native results go into a variable first: used inline the call doesn't run.
  let keys = ModKeybindsMenu_ComboKeys(value);
  if ArraySize(keys) == 0 {
    let text = ModKeybindsMenu_KeyText(value);
    return StrContains(StrLower(text), query);
  }
  for key in keys {
    let text = ModKeybindsMenu_KeyText(key);
    if StrContains(StrLower(text), query) {
      return true;
    }
  }
  return false;
}
