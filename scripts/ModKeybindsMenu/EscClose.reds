module ModKeybindsMenu

// A zoomed device (computer, terminal) closes on Exit's press, the pause menu opens on OpenPauseMenu's
// release. With Cancel/Close on Escape (the pause key, fixed) one press did both. While zoomed the device
// hears every action and gets the pause press first: it drops that release, as the game's phone and radio
// lists do (DontSendReleaseEvent on OpenPauseMenu). Only while Cancel/Close is on Escape, so with it on
// another key Escape at a device still pauses.
@wrapMethod(InteractiveDevice)
protected cb func OnAction(action: ListenerAction, consumer: ListenerActionConsumer) -> Bool {
  if Equals(ListenerAction.GetName(action), n"OpenPauseMenu")
    && Equals(ListenerAction.GetType(action), gameinputActionType.BUTTON_PRESSED)
    && this.GetDevicePS().IsAdvancedInteractionModeOn()
    && ModKeybindsCancelOnEscape(this.GetGame()) {
    ListenerActionConsumer.DontSendReleaseEvent(consumer);
  }
  return wrappedMethod(action, consumer);
}

private func ModKeybindsCancelOnEscape(game: GameInstance) -> Bool {
  let v = GameInstance.GetSettingsSystem(game).GetVar(n"/key_bindings/SettingsModKeySettingsUI", n"MKKey_cancelSelection") as ConfigVarName;
  return IsDefined(v) && Equals(v.GetValue(), n"IK_Escape");
}
