#pragma once

// A chord names emulated buttons so changes to host mappings do not change the sequence.
struct ChordSequence {
  static constexpr u32 Hold = 3;  //emulated frames per press
  static constexpr u32 DefaultDelay = 3;
  static constexpr u32 MaxDelay = 60;

  string name, system, port, device, sequence;
  u32 delay = DefaultDelay;  //released frames between presses

  // Store pasted lines as a single BML value. A wrapped comma or + already separates the buttons.
  auto setSequence(string text) -> void {
    sequence = {};
    for(auto& line : nall::split_and_strip(text.replace("\r", "\n"), "\n")) {
      if(!line) continue;
      if(sequence && !line.beginsWith(",") && !line.beginsWith("+")) {
        if(!sequence.endsWith(",") && !sequence.endsWith("+")) sequence.append(",");
        sequence.append(" ");
      }
      sequence.append(line);
    }
  }

  auto load(Markup::Node node) -> void {
    name = node["Name"].text();
    system = node["System"].text();
    port = node["Port"].text();
    device = node["Device"].text();
    setSequence(node["Sequence"].text());
    auto frames = node["Delay"].natural();
    delay = frames && frames <= MaxDelay ? frames : DefaultDelay;
  }

  auto save() const -> Markup::Node {
    Markup::Node node{"Chord"};
    node("Name").setValue(name);
    node("System").setValue(system);
    node("Port").setValue(port);
    node("Device").setValue(device);
    node("Sequence").setValue(sequence);
    node("Delay").setValue(delay);
    return node;
  }
};

// Owned by the emulation thread. A new trigger replaces the entire sequence between frames.
struct ChordPlayback {
  // Return an error without replacing the current sequence if any imported or typed step is invalid.
  auto start(const ChordSequence& chord, const std::vector<string>& buttons) -> string {
    auto& text = chord.sequence;
    auto space = [](char c) { return c == ' ' || c == '\t'; };
    auto separator = [&](char c) { return space(c) || c == ',' || c == '+'; };
    u32 offset = 0;
    auto skipSpaces = [&] { while(offset < text.size() && space(text[offset])) offset++; };
    skipSpaces();
    if(offset == text.size()) return "Enter a sequence of buttons.";

    std::vector<std::vector<string>> parsed;
    bool together = false;
    while(true) {
      if(offset == text.size() || separator(text[offset])) return "Enter a button for each step.";

      // Prefer the longest complete button name so spaces inside "Top Fire" stay part of the name.
      const string* match = nullptr;
      for(auto& button : buttons) {
        if(!button || button.size() > text.size() - offset) continue;
        if(match && button.size() <= match->size()) continue;
        u32 end = offset + button.size();
        if(end < text.size() && !separator(text[end])) continue;
        if(button.iequals({text.data() + offset, button.size()})) match = &button;
      }
      if(!match) {
        u32 end = offset;
        while(end < text.size() && !separator(text[end])) end++;
        return {"Unknown button for ", chord.device, ": ", text.slice(offset, end - offset)};
      }
      if(!together) parsed.emplace_back();
      parsed.back().push_back(*match);
      offset += match->size();

      // Ignore spaces around explicit separators. Only + extends the current press.
      skipSpaces();
      if(offset == text.size()) break;
      together = text[offset] == '+';
      if(together || text[offset] == ',') offset++;
      skipSpaces();
    }

    steps = std::move(parsed);
    port = chord.port;
    device = chord.device;
    delay = chord.delay;
    index = frame = 0;
    return {};
  }

  auto pressed(const string& portName, const string& deviceName, const string& button) const -> bool {
    if(steps.empty() || frame >= ChordSequence::Hold || port != portName || device != deviceName) return false;
    auto& group = steps[index];
    return std::ranges::find(group, button) != group.end();
  }

  // A release interval separates even identical consecutive buttons.
  auto advance() -> void {
    if(steps.empty() || ++frame < ChordSequence::Hold + delay) return;
    frame = 0;
    if(++index == steps.size()) stop();
  }

  auto stop() -> void { steps.clear(); }

private:
  std::vector<std::vector<string>> steps;
  string port, device;
  u32 delay = 0, index = 0, frame = 0;
};
