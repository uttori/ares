#include <nall/main.hpp>
#include <algorithm>
#include <stdexcept>
using namespace nall;
#include "../../desktop-ui/input/chord.hpp"

auto require(bool condition, const char* message) -> void {
  if(!condition) throw std::runtime_error(message);
}

auto nall::main(Arguments) -> void {
  std::vector<string> buttons{"Up", "A", "B", "Start", "Top", "Top Fire", "L", "Down", "Y", "R"};
  ChordSequence chord{"Test", "System", "Port 1", "Gamepad", "up, Up, A + b, Top Fire"};
  ChordPlayback playback;
  auto pressed = [&](string name) { return playback.pressed(chord.port, chord.device, name); };

  require(!playback.start(chord, buttons), "Valid sequence rejected");
  require(!playback.pressed("Port 2", chord.device, "Up"), "Input leaked to another player");
  require(!playback.pressed(chord.port, "Mouse", "Up"), "Input leaked to another device");
  for(u32 repeat : range(2)) {
    for(u32 frame : range(3)) {
      require(pressed("Up") && pressed("Up") && !pressed("A"), "Polling changed the held button");
      playback.advance();
    }
    for(u32 frame : range(3)) {
      require(!pressed("Up") && !pressed("A"), "Missing release between presses");
      playback.advance();
    }
  }
  require(pressed("A") && pressed("B"), "Simultaneous press lost");
  for(u32 frame : range(6)) playback.advance();
  require(pressed("Top Fire"), "Multi-word button lost");
  for(u32 frame : range(12)) playback.advance();
  require(!pressed("Top Fire") && !pressed("Up"), "Finished chord repeated");

  chord.delay = 1;
  chord.sequence = "A, B";
  require(!playback.start(chord, buttons), "Custom delay rejected");
  for(u32 frame : range(ChordSequence::Hold)) playback.advance();
  require(!pressed("A") && !pressed("B"), "Missing one-frame gap");
  playback.advance();
  require(pressed("B"), "Incorrect delay");
  require(!playback.start(chord, buttons) && pressed("A") && !pressed("B"), "Retrigger did not restart");
  playback.stop();
  require(!pressed("A"), "Cancellation left a button held");

  for(auto sequence : {"", " ", "A, Unknown", "A,,B", "A+", "+A", "A,", ",A", "A++B", "A + , B", "A BUp"}) {
    chord.sequence = sequence;
    require((bool)playback.start(chord, buttons), "Invalid sequence accepted");
    require(!pressed("A"), "Invalid sequence partially played");
  }

  chord.setSequence("  Up,\r\nUp\n\nA +\nB\n Start ");
  require(chord.sequence == "Up, Up, A + B, Start", "Pasted lines introduced extra steps");
  require(!playback.start(chord, buttons), "Multiline sequence rejected");

  chord.setSequence("L L L Down L Down Y B R L");
  require(!playback.start(chord, buttons), "Space-separated sequence rejected");
  for(auto button : {"L", "L", "L", "Down", "L", "Down", "Y", "B", "R", "L"}) {
    require(pressed(button), "Pasted button missing or out of order");
    for(u32 frame : range(ChordSequence::Hold)) playback.advance();
    require(!pressed(button), "Repeated button was not released");
    for(u32 frame : range(chord.delay)) playback.advance();
  }
  require(!pressed("L"), "Pasted sequence did not finish");

  chord.setSequence("A  Top Fire + b\tUp, Start");
  require(!playback.start(chord, buttons) && pressed("A"), "Mixed separators rejected");
  for(u32 frame : range(ChordSequence::Hold + chord.delay)) playback.advance();
  require(pressed("Top Fire") && pressed("B") && !pressed("Top"), "Multi-word combination split");
  for(u32 frame : range(ChordSequence::Hold + chord.delay)) playback.advance();
  require(pressed("Up") && !pressed("B"), "Tab did not end the simultaneous press");

  chord.sequence = "A";
  for(u32 step : range(1024)) chord.sequence.append(", Start");
  Markup::Node settings;
  settings("Chords").append(chord.save());
  settings("Chords").append(chord.save());
  auto document = BML::unserialize(BML::serialize(settings, " "), " ");
  auto nodes = document.find("Chords/Chord");
  require(nodes.size() == 2, "Multiple chords were not preserved");
  ChordSequence loaded;
  loaded.load(nodes.front());
  require(loaded.name == chord.name && loaded.system == chord.system && loaded.port == chord.port
    && loaded.device == chord.device && loaded.sequence == chord.sequence && loaded.delay == 1, "Settings round trip failed");
  require(!playback.start(loaded, buttons), "Long sequence rejected");
  for(u32 frame : range(1024 * (ChordSequence::Hold + loaded.delay))) playback.advance();
  require(pressed("Start"), "Long sequence truncated");
  for(auto value : {"", "0", "61", "invalid"}) {
    nodes.front()("Delay").setValue(value);
    loaded.load(nodes.front());
    require(loaded.delay == ChordSequence::DefaultDelay, "Invalid delay did not fall back to the default");
  }
}
