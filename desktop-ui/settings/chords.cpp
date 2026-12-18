auto ChordSettings::construct() -> void {
  setCollapsible();
  setVisible(false);

  chordList.setHeadered().onChange([&] { eventChange(); });
  nameLabel.setText("Name:");
  newButton.setText("New").onActivate([&] {
    chordList.selectNone();
    eventChange();
    nameEdit.setFocused();
  });
  deleteButton.setText("Delete").onActivate([&] {
    if(auto item = chordList.selected()) {
      inputManager.chords.erase(inputManager.chords.begin() + item.offset());
      reload();
    }
  });

  for(auto& system : emulators) {
    if(!system->ports.empty()) systemList.append(ComboButtonItem().setText(system->name));
  }
  systemList.onChange([&] { systemChange(); });
  portList.onChange([&] { portChange(); });
  deviceList.onChange([&] { deviceChange(); });

  sequenceLabel.setText("Sequence:").setFont(Font().setBold());
  appendButton.setText("Append").onActivate([&] {
    string sequence = sequenceEdit.text().strip();
    if(sequence && !sequence.endsWith(",") && !sequence.endsWith("+")) sequence.append(", ");
    sequenceEdit.setText(sequence.append(buttonList.selected().text()));
  });
  sequenceHint.setText("Separate steps with spaces, commas or new lines. Use + to press buttons together.")
    .setFont(Font().setSize(7.0)).setForegroundColor(SystemColor::Sublabel);
  delayLabel.setText({"Hold for ", ChordSequence::Hold, " frames. Delay between steps:"});
  delaySlider.setLength(ChordSequence::MaxDelay).onChange([&] {
    u32 delay = delaySlider.position() + 1;
    delayValue.setText({delay, delay == 1 ? " frame" : " frames"});
  });

  spacer.setFocusable();
  assignButton.setText("Assign").onActivate([&] { eventAssign(); });
  clearButton.setText("Clear").onActivate([&] {
    trigger.unbind();
    refresh();
  });
  saveButton.setText("Save").onActivate([&] { save(); });
  reload();
}

auto ChordSettings::reload(s32 selection) -> void {
  chordList.reset();
  chordList.append(TableViewColumn().setText("Name").setExpandable());
  chordList.append(TableViewColumn().setText("System"));
  chordList.append(TableViewColumn().setText("Mapping").setExpandable());
  for(auto& chord : inputManager.chords) {
    TableViewItem item{&chordList};
    item.append(TableViewCell().setText(chord.name).setFont(Font().setBold()));
    item.append(TableViewCell().setText(chord.system));
    item.append(TableViewCell());
  }
  if(selection >= 0) chordList.item(selection).setSelected();
  eventChange();
}

auto ChordSettings::refresh() -> void {
  for(auto item : chordList.items()) {
    auto& mapping = inputManager.chords[item.offset()].trigger;
    auto& binding = mapping.bindings[0];
    item.cell(2).setIcon(binding.icon()).setText(mapping.assigned() ? binding.text() : "Unassigned");
  }
  chordList.resizeColumns();
  trigger.bind();
  if(!assigning) {
    assignButton.setText("Assign");
    clearButton.setEnabled(trigger.assigned());
    saveButton.setEnabled();
    auto text = trigger.bindings[0].text();
    assignLabel.setText(text ? string{"Mapping: ", text} : "Key assignment is optional");
  }
}

auto ChordSettings::eventChange() -> void {
  cancelAssignment();
  InputChord chord;
  if(auto item = chordList.selected()) {
    chord = inputManager.chords[item.offset()];
  } else if(emulator) {
    chord.system = emulator->name;
  }

  nameEdit.setText(chord.name);
  for(auto item : systemList.items()) {
    if(item.text() == chord.system) item.setSelected();
  }
  systemChange(chord.port, chord.device);
  sequenceEdit.setText(chord.sequence);
  delaySlider.setPosition(chord.delay - 1).doChange();
  trigger = chord.trigger;
  deleteButton.setEnabled((bool)chordList.selected());
  refresh();
}

auto ChordSettings::systemChange(string port, string device) -> void {
  portList.reset();
  for(auto& inputPort : Emulator::enumeratePorts(systemList.selected().text())) {
    ComboButtonItem item{&portList};
    item.setText(inputPort.name);
    if(inputPort.name == port) item.setSelected();
  }
  portChange(device);
}

auto ChordSettings::portChange(string device) -> void {
  deviceList.reset();
  auto& ports = Emulator::enumeratePorts(systemList.selected().text());
  if(auto port = portList.selected()) {
    for(auto& inputDevice : ports[port.offset()].devices) {
      ComboButtonItem item{&deviceList};
      item.setText(inputDevice.name);
      if(inputDevice.name == device) item.setSelected();
    }
  }
  deviceChange();
}

auto ChordSettings::deviceChange() -> void {
  buttonList.reset();
  for(auto& button : target().buttons()) {
    buttonList.append(ComboButtonItem().setText(button));
  }
  appendButton.setEnabled(buttonList.itemCount() > 0);
}

auto ChordSettings::target() -> InputChord {
  InputChord chord;
  chord.system = systemList.selected().text();
  chord.port = portList.selected().text();
  chord.device = deviceList.selected().text();
  return chord;
}

auto ChordSettings::save() -> void {
  auto chord = target();
  chord.name = nameEdit.text().strip();
  chord.setSequence(sequenceEdit.text());
  chord.delay = delaySlider.position() + 1;
  chord.trigger = trigger;
  auto error = [&](string message) {
    MessageDialog().setText(message).setAlignment(settingsWindow).error();
  };
  if(!chord.name) return error("Enter a chord name.");
  if(auto message = ChordPlayback().start(chord, chord.buttons())) return error(message);

  auto& chords = inputManager.chords;
  auto item = chordList.selected();
  u32 index = item ? item.offset() : chords.size();
  // Unassigned chords can coexist. Only a real trigger must be unique within a system.
  if(trigger.assigned()) {
    for(u32 i : range(chords.size())) {
      if(i == index || chords[i].system != chord.system) continue;
      if(chords[i].trigger.assignments[0] == trigger.assignments[0]) {
        return error({"This mapping is already assigned to ", chords[i].name, "."});
      }
    }
  }

  if(!item) chords.emplace_back();
  chords[index] = std::move(chord);
  reload(index);
}

auto ChordSettings::eventAssign() -> void {
  if(assigning) {
    cancelAssignment();
    return refresh();
  }
  inputManager.poll(true);
  if(ruby::input.driver() == "None") {
    return (void)MessageDialog().setText("Select an input driver before assigning a chord.").setAlignment(settingsWindow).error();
  }

  timer.setEnabled(false);
  assigning = true;
  settingsWindow.setDismissable(false);
  assignButton.setText("Cancel");
  clearButton.setEnabled(false);
  saveButton.setEnabled(false);
  assignLabel.setText("Press a key or button (Escape to cancel) ...");
  spacer.setFocused();
}

auto ChordSettings::cancelAssignment() -> void {
  assigning = false;
  timer.setEnabled(false);
  settingsWindow.setDismissable(true);
}

auto ChordSettings::eventInput(std::shared_ptr<HID::Device> device, u32 groupID, u32 inputID, s16 oldValue, s16 newValue) -> void {
  if(!assigning || !settingsWindow.focused() || device->isMouse()) return;
  // Bind into a temporary so Escape leaves the previous trigger intact.
  InputDigital mapping;
  if(!mapping.bind(0, device, groupID, inputID, oldValue, newValue)) return;
  if(mapping.assigned()) trigger = mapping;
  assigning = false;
  refresh();

  // Wait for the captured key to clear the native event queue before allowing dismissal.
  timer.onActivate([&] {
    cancelAssignment();
    chordList.setFocused();
  }).setInterval(200).setEnabled();
}

auto ChordSettings::setVisible(bool visible) -> ChordSettings& {
  if(!visible) cancelAssignment();
  if(visible) refresh();
  VerticalLayout::setVisible(visible);
  return *this;
}
