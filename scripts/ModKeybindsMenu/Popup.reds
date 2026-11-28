module ModKeybindsMenu

// The plugin's popups with a list: the game's message popup shows one plain text. The first line stays
// as the message; the lines after it are drawn here like the menu's own rows, smaller, the action
// names in the title's red and the key's icon at the right.
//   "[<key icon tag>|LB]  Dodge/Dash, Roll Left"   a row with its key: the icon, and its name as text
//   "Crouch (Hold) / Dive"                      a row without one
//   "~+8 more keys"                             a note, dimmed

@wrapMethod(GenericMessageNotification)
protected cb func OnInitialize() -> Bool {
  let result = wrappedMethod();
  // Find button (Search.reds): the same popup waits for keys and shows them as they are held.
  if IsDefined(this.m_data) && Equals(this.m_data.title, GetLocalizedTextByKey(n"UI-Settings-KeyBindings")) && ModKeybindsSearchState.Get().finding {
    this.ModKeybindsSetupFind();
    return result;
  }
  let message = inkWidgetRef.Get(this.m_message) as inkText;
  let title = inkWidgetRef.Get(this.m_title) as inkText;
  let parent = IsDefined(message) ? message.GetParentWidget() as inkCompoundWidget : null;
  let first: String;
  let rest: String;
  if !IsDefined(this.m_data) || !IsDefined(parent) || !IsDefined(title) || NotEquals(this.m_data.title, GetLocalizedTextByKey(n"UI-Settings-KeyBindings"))
    || !StrSplitFirst(this.m_data.message, "\n", first, rest) {
    return result;
  }
  message.SetText(first);
  let list = new inkVerticalPanel();
  list.SetName(n"modKeybindsList");
  let margin = message.GetMargin();
  list.SetMargin(margin.left, 14.0, margin.right, margin.bottom);
  margin.bottom = 0.0;
  message.SetMargin(margin);
  list.SetHAlign(message.GetHAlign());
  // Right after the message.
  let index = 0;
  let i = 0;
  while i < parent.GetNumChildren() {
    if Equals(parent.GetWidgetByIndex(i), message) {
      index = i + 1;
    }
    i += 1;
  }
  list.Reparent(parent, index);
  let size = Cast<Int32>(Cast<Float>(message.GetFontSize()) * 0.8);
  let lines = StrSplit(rest, "\n");
  let noted = false;
  for line in lines {
    let row = new inkCanvas();
    row.SetSize(820.0, Cast<Float>(size) * 1.6);
    row.Reparent(list, -1);
    let key: String;
    let label = line;
    let note = StrBeginsWith(line, "~");
    if note {
      label = StrMid(line, 1);
      // The notes stand a little apart from the rows.
      if !noted {
        row.SetMargin(0.0, 10.0, 0.0, 0.0);
      }
      noted = true;
    } else {
      if StrBeginsWith(line, "[") && StrSplitFirst(line, "]  ", key, label) {
        let icon: String;
        let name: String;
        StrSplitFirst(StrMid(key, 1), "|", icon, name);
        // Key icons need the rich text widget (as the menu's key boxes use); without one, the key's name.
        let keyText = Reflection.GetClass(n"inkRichTextBoxWidget").MakeHandle() as inkText;
        if !IsDefined(keyText) {
          keyText = new inkText();
          icon = name;
        }
        // The cyan of the menu's key icons.
        keyText.SetTintColor(new HDRColor(0.368, 0.964, 1.0, 1.0));
        keyText.SetFontFamily("base\\gameplay\\gui\\fonts\\raj\\raj.inkfontfamily", message.GetFontStyle());
        keyText.SetFontSize(size);
        keyText.SetAnchor(inkEAnchor.CenterRight);
        keyText.SetAnchorPoint(1.0, 0.5);
        keyText.SetText(icon);
        keyText.Reparent(row, -1);
      }
    }
    let text = new inkText();
    text.SetFontFamily("base\\gameplay\\gui\\fonts\\raj\\raj.inkfontfamily", message.GetFontStyle());
    text.SetFontSize(size);
    text.SetTintColor(note ? message.GetTintColor() : title.GetTintColor());
    text.SetOpacity(note ? 0.55 : 1.0);
    text.SetAnchor(inkEAnchor.CenterLeft);
    text.SetAnchorPoint(0.0, 0.5);
    text.SetText(label);
    text.Reparent(row, -1);
  }
  return result;
}

// ---- Find button -------------------------------------------------------------------------------
// Under the message, the keys or buttons held right now, as the menu's key icons. Keys already down
// when the popup opens count once released and pressed again. The first key held and one pressed
// with it make a combination. When all are released the popup closes and they become the search.
// Every button is a search: the popup's own Cancel (B, Escape, its button) is turned off.

@addField(GenericMessageNotification)
private let m_modKeybindsFind: Bool;

// The popup's buttons and actions (proceed, cancel) do nothing while it waits for keys.
@wrapMethod(GenericMessageNotification)
protected cb func OnHandlePressInput(evt: ref<inkPointerEvent>) -> Bool {
  if this.m_modKeybindsFind {
    return false;
  }
  return wrappedMethod(evt);
}

@addField(GenericMessageNotification)
private let m_modKeybindsKeys: wref<inkText>;

@addField(GenericMessageNotification)
private let m_modKeybindsIgnore: array<String>;

@addField(GenericMessageNotification)
private let m_modKeybindsSeq: array<String>;

@addField(GenericMessageNotification)
private let m_modKeybindsTick: ref<inkAnimProxy>;

@addField(GenericMessageNotification)
private let m_modKeybindsDone: Bool;

@addMethod(GenericMessageNotification)
private func ModKeybindsSetupFind() -> Void {
  let message = inkWidgetRef.Get(this.m_message) as inkText;
  let parent = IsDefined(message) ? message.GetParentWidget() as inkCompoundWidget : null;
  if !IsDefined(parent) {
    return;
  }
  this.m_modKeybindsFind = true;
  inkWidgetRef.SetVisible(this.m_buttonCancel, false);
  let row = new inkHorizontalPanel();
  row.SetName(n"modKeybindsFindRow");
  let margin = message.GetMargin();
  row.SetMargin(margin.left, 24.0, margin.right, margin.bottom);
  row.SetHAlign(message.GetHAlign());
  row.SetChildMargin(new inkMargin(0.0, 0.0, 24.0, 0.0));
  let index = 0;
  let i = 0;
  while i < parent.GetNumChildren() {
    if Equals(parent.GetWidgetByIndex(i), message) {
      index = i + 1;
    }
    i += 1;
  }
  row.Reparent(parent, index);
  let size = message.GetFontSize();
  let keys = Reflection.GetClass(n"inkRichTextBoxWidget").MakeHandle() as inkText;
  if !IsDefined(keys) {
    keys = new inkText();
  }
  keys.SetFontFamily("base\\gameplay\\gui\\fonts\\raj\\raj.inkfontfamily", message.GetFontStyle());
  keys.SetFontSize(Cast<Int32>(Cast<Float>(size) * 2.2));
  // The cyan of the menu's key icons.
  keys.SetTintColor(new HDRColor(0.368, 0.964, 1.0, 1.0));
  keys.SetVAlign(inkEVerticalAlign.Center);
  keys.SetFitToContent(true);
  keys.SetVisible(false);
  keys.Reparent(row, -1);
  this.m_modKeybindsKeys = keys;
  this.m_modKeybindsIgnore = this.ModKeybindsDown();
  // A tick every frame (as Codeware's text input does it): the plugin reports the keys down.
  let tick = new inkAnimTextValueProgress();
  tick.SetStartProgress(0.0);
  tick.SetEndProgress(0.0);
  tick.SetDuration(1.0 / 60.0);
  let def = new inkAnimDef();
  def.AddInterpolator(tick);
  let options: inkAnimOptions;
  options.loopInfinite = true;
  options.loopType = inkanimLoopType.Cycle;
  this.m_modKeybindsTick = message.PlayAnimationWithOptions(def, options);
  this.m_modKeybindsTick.RegisterToCallback(inkanimEventType.OnStartLoop, this, n"OnModKeybindsFindTick");
}

@addMethod(GenericMessageNotification)
private func ModKeybindsDown() -> array<String> {
  let down: array<String>;
  // Native results go into a variable first: used inline the call doesn't run.
  let raw = ModKeybindsMenu_KeysDown(ModKeybindsSearchState.Get().findPad);
  if StrLen(raw) > 0 {
    down = StrSplit(raw, "+");
  }
  return down;
}

@addMethod(GenericMessageNotification)
protected cb func OnModKeybindsFindTick(anim: ref<inkAnimProxy>) -> Bool {
  let state = ModKeybindsSearchState.Get();
  // Closed already (Cancel), or done.
  if this.m_modKeybindsDone || !state.finding {
    this.ModKeybindsStopFind();
    return false;
  }
  // Every button is a search, so the controller can't cancel. Escape on the keyboard closes the
  // popup without one (a controller put down or unplugged).
  if state.findPad {
    let other = ModKeybindsMenu_KeysDown(false);
    let otherKeys = StrSplit(other, "+");
    if ArrayContains(otherKeys, "IK_Escape") {
      this.ModKeybindsStopFind();
      state.found = "";
      this.Close(GenericMessageNotificationResult.Cancel);
      return false;
    }
  }
  let down = this.ModKeybindsDown();
  let still: array<String>;
  for key in this.m_modKeybindsIgnore {
    if ArrayContains(down, key) {
      ArrayPush(still, key);
    }
  }
  this.m_modKeybindsIgnore = still;
  let changed = false;
  for key in down {
    if !ArrayContains(this.m_modKeybindsIgnore, key) && !ArrayContains(this.m_modKeybindsSeq, key) && ArraySize(this.m_modKeybindsSeq) < 2 {
      ArrayPush(this.m_modKeybindsSeq, key);
      changed = true;
    }
  }
  if changed {
    this.ModKeybindsDrawKeys(state);
  }
  if ArraySize(this.m_modKeybindsSeq) == 0 {
    return false;
  }
  for key in this.m_modKeybindsSeq {
    if ArrayContains(down, key) {
      return false;
    }
  }
  // All released: the key or combination is the search.
  this.ModKeybindsStopFind();
  let one = ArraySize(this.m_modKeybindsSeq) == 1;
  let id = one ? this.m_modKeybindsSeq[0] : this.m_modKeybindsSeq[0] + "+" + this.m_modKeybindsSeq[1];
  // Native results go into a variable first: used inline the call doesn't run.
  let text = ModKeybindsMenu_KeyText(StringToName(id));
  state.found = text;
  this.Close(GenericMessageNotificationResult.OK);
  return false;
}

@addMethod(GenericMessageNotification)
private func ModKeybindsDrawKeys(state: ref<ModKeybindsSearchState>) -> Void {
  if !IsDefined(this.m_modKeybindsKeys) {
    return;
  }
  let text = "";
  for key in this.m_modKeybindsSeq {
    if StrLen(text) > 0 {
      text += "  +  ";
    }
    text += IsDefined(state.menu) ? state.menu.ModKeybindsKeyTag(StringToName(key)) : key;
  }
  this.m_modKeybindsKeys.SetText(text);
  this.m_modKeybindsKeys.SetVisible(StrLen(text) > 0);
}

@addMethod(GenericMessageNotification)
private func ModKeybindsStopFind() -> Void {
  this.m_modKeybindsDone = true;
  if IsDefined(this.m_modKeybindsTick) {
    this.m_modKeybindsTick.Stop();
    this.m_modKeybindsTick = null;
  }
}
