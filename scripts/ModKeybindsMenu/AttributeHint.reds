module ModKeybindsMenu

// The attribute tooltip's "Hold to Acquire" hint asks for ChoiceApply, the gameplay Primary Interaction,
// while the hold that spends the point is upgrade_attribute (UI Primary Interaction). With the two options
// on different keys the tooltip showed the key that does nothing. It asks for the acting action here.
@wrapMethod(PerkMenuTooltipController)
public func SetData(tooltipData: ref<ATooltipData>) -> Void {
  wrappedMethod(tooltipData);
  let hint = inkWidgetRef.Get(this.m_holdToUpgrade) as inkCompoundWidget;
  if !IsDefined(hint) {
    return;
  }
  let display = hint.GetWidgetByPathName(n"inputDisplayController");
  if !IsDefined(display) {
    return;
  }
  let controller = display.GetController() as inkInputDisplayController;
  if IsDefined(controller) && Equals(controller.GetInputAction(), n"ChoiceApply") {
    controller.SetInputAction(n"upgrade_attribute");
  }
}
