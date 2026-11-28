module ModKeybindsMenu

// "(Toggle)" entries: what they latched is let go where the game's own Toggle Aiming ends
// (AimingStateDecisions.GetShouldAimValue, ADSForcedOff): a scene above tier 3, or a restricted vehicle state
// below tier 3. Like the game's toggle it stays on through a menu (the game lets the action
// go while the menu takes the input; the plugin presses it again when the menu closes) and a device change.
// The plugin also lets go on death and when the session ends.
public class ModKeybindsToggle extends ScriptableSystem {
  private let m_psm: ref<IBlackboard>;
  private let m_ui: ref<IBlackboard>;
  private let m_sceneTier: ref<CallbackHandle>;
  private let m_vehicle: ref<CallbackHandle>;
  private let m_vitals: ref<CallbackHandle>;
  private let m_menu: ref<CallbackHandle>;

  private final func OnPlayerAttach(request: ref<PlayerAttachRequest>) -> Void {
    let player = request.owner as PlayerPuppet;
    if !IsDefined(player) {
      return;
    }
    let system = GameInstance.GetBlackboardSystem(player.GetGame());
    let psm = GetAllBlackboardDefs().PlayerStateMachine;
    this.m_psm = system.GetLocalInstanced(player.GetEntityID(), psm);
    if IsDefined(this.m_psm) {
      this.m_sceneTier = this.m_psm.RegisterListenerInt(psm.SceneTier, this, n"OnSceneTier");
      this.m_vehicle = this.m_psm.RegisterListenerInt(psm.Vehicle, this, n"OnVehicle");
      this.m_vitals = this.m_psm.RegisterListenerInt(psm.Vitals, this, n"OnVitals");
      this.ModKeybindsCheckRelease();
    }
    this.m_ui = system.Get(GetAllBlackboardDefs().UI_System);
    if IsDefined(this.m_ui) {
      this.m_menu = this.m_ui.RegisterListenerBool(GetAllBlackboardDefs().UI_System.IsInMenu, this, n"OnMenu");
    }
  }

  private final func OnPlayerDetach(request: ref<PlayerDetachRequest>) -> Void {
    let psm = GetAllBlackboardDefs().PlayerStateMachine;
    if IsDefined(this.m_psm) {
      this.m_psm.UnregisterListenerInt(psm.SceneTier, this.m_sceneTier);
      this.m_psm.UnregisterListenerInt(psm.Vehicle, this.m_vehicle);
      this.m_psm.UnregisterListenerInt(psm.Vitals, this.m_vitals);
    }
    if IsDefined(this.m_ui) {
      this.m_ui.UnregisterListenerBool(GetAllBlackboardDefs().UI_System.IsInMenu, this.m_menu);
    }
    ModKeybindsMenu_ReleaseToggles();
  }

  protected cb func OnSceneTier(value: Int32) -> Bool {
    this.ModKeybindsCheckRelease();
    return false;
  }

  protected cb func OnVehicle(value: Int32) -> Bool {
    this.ModKeybindsCheckRelease();
    return false;
  }

  protected cb func OnVitals(value: Int32) -> Bool {
    this.ModKeybindsCheckRelease();
    return false;
  }

  private final func ModKeybindsCheckRelease() -> Void {
    let psm = GetAllBlackboardDefs().PlayerStateMachine;
    let tier = this.m_psm.GetInt(psm.SceneTier);
    let vehicle = this.m_psm.GetInt(psm.Vehicle);
    if tier > 3 || this.m_psm.GetInt(psm.Vitals) == EnumInt(gamePSMVitals.Dead) ||
       (tier < 3 && vehicle != EnumInt(gamePSMVehicle.Default) && vehicle != EnumInt(gamePSMVehicle.Combat) &&
       vehicle != EnumInt(gamePSMVehicle.DriverCombat)) {
      ModKeybindsMenu_ReleaseToggles();
    }
  }

  protected cb func OnMenu(value: Bool) -> Bool {
    if !value {
      ModKeybindsMenu_ResumeToggles();
    }
    return false;
  }
}
