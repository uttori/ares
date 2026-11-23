auto SuperFX::serialize(serializer& s) -> void {
  // Legacy states contain cache/pipeline bytes without physical provenance.
  if(s.reading()) {
    captureTrace = {};
    captureTrace.cacheOrigins.fill(CaptureTrace::unknown);
  }
  GSU::serialize(s);
  Thread::serialize(s);
  s(ram);
  s(bram);
}
