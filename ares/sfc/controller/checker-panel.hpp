// The front panel shares host input bindings with port 1. The cartridge samples its
// matrix through $21C6 and the insertion switch separately through $21C2.
struct CheckerPanel : Controller {
  Node::Input::Button keys[4][6], start, insert;

  CheckerPanel(Node::Port parent) {
    node = parent->append<Node::Peripheral>("NUS Checker Panel");
    const char* names[4][6] = {
      {"7", "4", "1", "0", "Blue", "Left"},
      {"8", "5", "2", "F", "Up", "Down"},
      {"9", "6", "3", "E", "Exit", "Right"},
      {"A", "B", "C", "D", "OK", "Key 17"},
    };
    for(auto row : range(4)) {
      for(auto col : range(6)) keys[row][col] = node->append<Node::Input::Button>(names[row][col]);
    }
    start = node->append<Node::Input::Button>("Start");
    insert = node->append<Node::Input::Button>("Insert");
  }

  auto pressed(Node::Input::Button key) -> bool {
    platform->input(key);
    return key->value();
  }

  // Row select and column data are both active low. Multiple closed keys combine electrically.
  auto readRow(u8 select) -> u8 {
    u8 value = 0xff;
    for(auto row : range(4)) {
      if(select & (8 >> row)) continue;
      for(auto col : range(6)) {
        if(pressed(keys[row][col])) value &= ~(1 << col);
      }
    }
    if(!(select & 8) && pressed(start)) value &= 0x7f;
    return value;
  }
};
