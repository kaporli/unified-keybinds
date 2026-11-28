module ModKeybindsMenu

@if(ModuleExists("QuickWeaponUpgrades"))
import QuickWeaponUpgrades.*

// A menu's hint for a hold action ("Hold to Upgrade" on E): while it shows, the other actions on its
// keyboard key in that menu give way (Next Item on E: the tab switch), so holding the key does what the
// hint says. The plugin knows which actions those are (Keybinds::HoldHintPartners); the scripts report
// the hints that come and go.

@addField(ButtonHintListItem)
private let m_modKeybindsHint: CName;

@addField(ButtonHintListItem)
private let m_modKeybindsHintGen: Int32;

@wrapMethod(ButtonHintListItem)
public final func SetData(action: CName, const label: script_ref<String>) -> Void {
  wrappedMethod(action, label);
  if NotEquals(this.m_modKeybindsHint, action) {
    if NotEquals(this.m_modKeybindsHint, n"") {
      ModKeybindsMenu_HoldHint(this.m_modKeybindsHint, -1, this.m_modKeybindsHintGen);
    }
    this.m_modKeybindsHint = action;
    if NotEquals(action, n"") {
      this.m_modKeybindsHintGen = ModKeybindsMenu_HoldHint(action, 1, 0);
    }
  }
}

@addMethod(ButtonHintListItem)
protected cb func OnUninitialize() -> Bool {
  if NotEquals(this.m_modKeybindsHint, n"") {
    ModKeybindsMenu_HoldHint(this.m_modKeybindsHint, -1, this.m_modKeybindsHintGen);
    this.m_modKeybindsHint = n"";
  }
}

// Quick Weapon Upgrades: E upgrades the hovered iconic weapon (upgrade_cyberware), shown on its own strip
// rather than a hint.
@if(ModuleExists("QuickWeaponUpgrades"))
@addField(InventoryItemModeLogicController)
private let m_modKeybindsQwu: Bool;

@if(ModuleExists("QuickWeaponUpgrades"))
@addField(InventoryItemModeLogicController)
private let m_modKeybindsQwuGen: Int32;

@if(ModuleExists("QuickWeaponUpgrades"))
@addMethod(InventoryItemModeLogicController)
private final func ModKeybindsSetQwu(shown: Bool) -> Void {
  if NotEquals(this.m_modKeybindsQwu, shown) {
    this.m_modKeybindsQwu = shown;
    if shown {
      this.m_modKeybindsQwuGen = ModKeybindsMenu_HoldHint(n"upgrade_cyberware", 1, 0);
    } else {
      ModKeybindsMenu_HoldHint(n"upgrade_cyberware", -1, this.m_modKeybindsQwuGen);
    }
  }
}

@if(ModuleExists("QuickWeaponUpgrades"))
@wrapMethod(InventoryItemModeLogicController)
private final func SetInventoryItemButtonHintsHoverOver(const displayingData: script_ref<InventoryItemData>, opt display: ref<InventoryItemDisplayController>) -> Void {
  wrappedMethod(displayingData, display);
  this.ModKeybindsSetQwu(QWU_IsUpgradableIconic(InventoryItemData.GetGameItemData(displayingData)));
}

@if(ModuleExists("QuickWeaponUpgrades"))
@wrapMethod(InventoryItemModeLogicController)
private final func SetInventoryItemButtonHintsHoverOut() -> Void {
  wrappedMethod();
  this.ModKeybindsSetQwu(false);
}

@if(ModuleExists("QuickWeaponUpgrades"))
@wrapMethod(InventoryItemModeLogicController)
protected cb func OnUninitialize() -> Bool {
  this.ModKeybindsSetQwu(false);
  return wrappedMethod();
}

// The token upgrade popup (ripperdoc, Quick Weapon Upgrades): its hold button is no hint item, so it reports
// upgrade_cyberware for as long as it is open. The tab switch on that key gives way.
@addField(RipperdocTokenPopup)
private let m_modKeybindsShown: Bool;

@addField(RipperdocTokenPopup)
private let m_modKeybindsGen: Int32;

@wrapMethod(RipperdocTokenPopup)
protected cb func OnInitialize() -> Bool {
  let r = wrappedMethod();
  if !this.m_modKeybindsShown {
    this.m_modKeybindsShown = true;
    this.m_modKeybindsGen = ModKeybindsMenu_HoldHint(n"upgrade_cyberware", 1, 0);
  }
  return r;
}

@wrapMethod(RipperdocTokenPopup)
protected cb func OnUninitialize() -> Bool {
  if this.m_modKeybindsShown {
    this.m_modKeybindsShown = false;
    ModKeybindsMenu_HoldHint(n"upgrade_cyberware", -1, this.m_modKeybindsGen);
  }
  return wrappedMethod();
}
