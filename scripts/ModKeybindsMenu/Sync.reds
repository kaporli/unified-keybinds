module ModKeybindsMenu

// Keeps the mod sections in Controls > Key Bindings and Mod Settings key options in sync, and
// hands the keys to the plugin, which applies them to the input mappings.
// Mod Settings applies its saved key at startup, so it is the source when a session starts.
// After that, a change on either side is copied to the other.

// The key options Mod Settings lists, read in one pass. A change made from a CET mod runs this inside CET's
// call, which has 1 MB for every value returned until it ends: a read per entry ran out of it and crashed.
public class ModKeybindsModKeys {
  public let mods: array<CName>;
  public let categories: array<CName>;
  public let names: array<CName>;
  public let keys: array<CName>;

  // Index of the option an entry stands for, else -1.
  public func Find(name: CName) -> Int32 {
    // An entry for an option no input mapping carries: found by its mod, category and name.
    let at = ModKeybindsMenu_ModSettingsVar(name);
    if ArraySize(at) != 3 {
      return ArrayFindFirst(this.names, name);
    }
    let i = 0;
    while i < ArraySize(this.names) {
      if Equals(NameToString(this.names[i]), at[2]) && Equals(NameToString(this.mods[i]), at[0])
        && Equals(NameToString(this.categories[i]), at[1]) {
        return i;
      }
      i += 1;
    }
    return -1;
  }
}

// Mod Settings is optional: its classes are only named in the variant compiled when it is installed.
@if(ModuleExists("ModSettingsModule"))
public abstract class ModKeybindsModSettings {
  public static func Register(listener: ref<IScriptable>) -> Void {
    ModSettings.RegisterListenerToModifications(listener);
  }

  public static func Unregister(listener: ref<IScriptable>) -> Void {
    ModSettings.UnregisterListenerToModifications(listener);
  }

  // Every key option, for the entries of options no input mapping carries (listed from the next launch).
  public static func Report() -> Void {
    let mods: array<String>;
    let sections: array<String>;
    let categories: array<String>;
    let vars: array<String>;
    let labels: array<String>;
    let keys: array<String>;
    let defaults: array<String>;
    for mod in ModSettings.GetMods() {
      let section = GetLocalizedTextByKey(mod);
      if StrLen(section) == 0 {
        section = NameToString(mod);
      }
      let cats = ModSettings.GetCategories(mod);
      if !ArrayContains(cats, n"None") {
        ArrayPush(cats, n"None");
      }
      for category in cats {
        for v in ModSettings.GetVars(mod, category) {
          let kb = v as ModConfigVarKeyBinding;
          if IsDefined(kb) {
            let label = GetLocalizedTextByKey(kb.GetDisplayName());
            if StrLen(label) == 0 {
              label = NameToString(kb.GetDisplayName());
            }
            ArrayPush(mods, NameToString(mod));
            ArrayPush(sections, section);
            ArrayPush(categories, NameToString(category));
            ArrayPush(vars, NameToString(kb.GetName()));
            ArrayPush(labels, label);
            ArrayPush(keys, NameToString(kb.GetValueName()));
            ArrayPush(defaults, NameToString(kb.GetDefaultValueName()));
          }
        }
      }
    }
    ModKeybindsMenu_SetModSettingsKeys(mods, sections, categories, vars, labels, keys, defaults);
  }

  public static func Read() -> ref<ModKeybindsModKeys> {
    let out = new ModKeybindsModKeys();
    for mod in ModSettings.GetMods() {
      // GetCategories leaves out options without a category
      let categories = ModSettings.GetCategories(mod);
      if !ArrayContains(categories, n"None") {
        ArrayPush(categories, n"None");
      }
      for category in categories {
        for v in ModSettings.GetVars(mod, category) {
          let kb = v as ModConfigVarKeyBinding;
          if IsDefined(kb) {
            ArrayPush(out.mods, mod);
            ArrayPush(out.categories, category);
            ArrayPush(out.names, kb.GetName());
            ArrayPush(out.keys, kb.GetValueName());
          }
        }
      }
    }
    return out;
  }

  public static func SetKey(mod: CName, category: CName, name: CName, key: CName) -> Void {
    for v in ModSettings.GetVars(mod, category) {
      let kb = v as ModConfigVarKeyBinding;
      if IsDefined(kb) && Equals(kb.GetName(), name) {
        if NotEquals(kb.GetValueName(), key) {
          kb.SetValueName(key);
          ModSettings.AcceptChanges();
        }
        return;
      }
    }
  }
}

@if(!ModuleExists("ModSettingsModule"))
public abstract class ModKeybindsModSettings {
  public static func Register(listener: ref<IScriptable>) -> Void {}

  public static func Unregister(listener: ref<IScriptable>) -> Void {}

  public static func Report() -> Void {}

  public static func Read() -> ref<ModKeybindsModKeys> {
    return new ModKeybindsModKeys();
  }

  public static func SetKey(mod: CName, category: CName, name: CName, key: CName) -> Void {}
}

public class ModKeybindsSystem extends ScriptableSystem {
  private let m_listeners: array<ref<ModKeybindsListener>>;
  private let m_modKeys: ref<ModKeybindsModKeys>;
  private let m_busy: Bool;

  private func OnAttach() -> Void {
    let seen: array<CName>;
    for group in ModKeybindsMenu_Groups() {
      if !ArrayContains(seen, group) {
        ArrayPush(seen, group);
        let listener = new ModKeybindsListener();
        listener.Start(this, group);
        ArrayPush(this.m_listeners, listener);
      }
    }
    this.CopyModSettingsToMenu();
    ModKeybindsModSettings.Register(this);
    ModKeybindsModSettings.Report();
  }

  private func OnDetach() -> Void {
    ModKeybindsModSettings.Unregister(this);
    ArrayClear(this.m_listeners);
  }

  private func MenuVar(group: CName, name: CName) -> ref<ConfigVarName> {
    let settings = GameInstance.GetSettingsSystem(this.GetGameInstance()).GetGroup(group);
    if !IsDefined(settings) {
      return null;
    }
    return settings.GetVar(name) as ConfigVarName;
  }

  private func CopyModSettingsToMenu() -> Void {
    if this.m_busy {
      return;
    }
    this.m_busy = true;
    let settings = GameInstance.GetSettingsSystem(this.GetGameInstance());
    let names = ModKeybindsMenu_Names();
    let defaults = ModKeybindsMenu_Defaults();
    let groups = ModKeybindsMenu_Groups();
    let saved = ModKeybindsMenu_Saved();
    this.m_modKeys = ModKeybindsModSettings.Read();
    let changed = false;
    let keys: array<CName>;
    let i = 0;
    while i < ArraySize(names) {
      let menu = this.MenuVar(groups[i], names[i]);
      if IsDefined(menu) {
        // Mod sections are kept out of UserSettings.json between sessions (see the plugin),
        // so a session starts with them empty: take Mod Settings' key, else the saved one,
        // else the key from the mod's input file. IK_None (unbound by the player) is a key
        // like any other here; None means never set.
        let wanted = menu.GetValue();
        let at = this.m_modKeys.Find(names[i]);
        if at >= 0 {
          wanted = this.m_modKeys.keys[at];
        }
        // Mod Settings holds one key: a key combination picked in this menu stays.
        let savedCombo = StrContains(NameToString(saved[i]), "+");
        if (Equals(wanted, n"None") || savedCombo) && NotEquals(saved[i], n"None") {
          wanted = saved[i];
        }
        if Equals(wanted, n"None") {
          wanted = defaults[i];
        }
        if NotEquals(menu.GetValue(), wanted) {
          menu.SetValue(wanted);
          changed = true;
        }
        ArrayPush(keys, wanted);
      } else {
        ArrayPush(keys, defaults[i]);
      }
      i += 1;
    }
    ModKeybindsMenu_SetKeys(names, keys);
    if changed {
      if settings.NeedsConfirmation() {
        settings.ConfirmChanges();
      }
      new inkMenuScenario().GetSystemRequestsHandler().RequestSaveUserSettings();
    }
    this.m_busy = false;
  }

  public func OnMenuChanged(group: CName, name: CName) -> Void {
    if this.m_busy {
      return;
    }
    let menu = this.MenuVar(group, name);
    if IsDefined(menu) {
      ModKeybindsMenu_SetKeys([name], [menu.GetValue()]);
      ModKeybindsRcf.MenuChanged(this.GetGameInstance(), name, menu.GetValue());
    }
    // A key combination can't go into Mod Settings.
    if IsDefined(menu) && IsDefined(this.m_modKeys) && !StrContains(NameToString(menu.GetValue()), "+") {
      let at = this.m_modKeys.Find(name);
      if at >= 0 {
        this.m_busy = true;
        ModKeybindsModSettings.SetKey(this.m_modKeys.mods[at], this.m_modKeys.categories[at], this.m_modKeys.names[at], menu.GetValue());
        this.m_busy = false;
      }
    }
  }

  // Called by Mod Settings when one of its options changes.
  public func OnModSettingsChange() -> Void {
    this.CopyModSettingsToMenu();
  }
}

// Watches one mod section of the Key Bindings menu.
public class ModKeybindsListener extends ConfigVarListener {
  private let m_system: wref<ModKeybindsSystem>;
  private let m_group: CName;

  public func Start(system: ref<ModKeybindsSystem>, group: CName) -> Void {
    this.m_system = system;
    this.m_group = group;
    this.Register(group);
  }

  protected cb func OnVarModified(groupPath: CName, varName: CName, varType: ConfigVarType, reason: ConfigChangeReason) {
    if Equals(reason, ConfigChangeReason.Accepted) && Equals(groupPath, this.m_group) && IsDefined(this.m_system) {
      this.m_system.OnMenuChanged(groupPath, varName);
    }
  }
}
