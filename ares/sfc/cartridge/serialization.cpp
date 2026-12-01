auto Cartridge::serialize(serializer& s) -> void {
  s(ram);
  if(checker.bytes) s(checker);
  if(btGameCart.active()) s(btGameCart);
}
