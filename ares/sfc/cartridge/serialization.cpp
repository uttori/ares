auto Cartridge::serialize(serializer& s) -> void {
  s(ram);
  if(checker.bytes) s(checker);
}
