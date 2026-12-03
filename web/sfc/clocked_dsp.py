"""Generate the wasm DSP clock steps from the pinned ares implementation."""
import shutil


def prepare_dsp(ares, destination):
    """Keep the original order of all 32 DSP phases and their individual SMP yield points."""
    sfc = ares / 'ares/sfc'
    for name in ('dsp', 'smp'):
        shutil.copytree(sfc / name, destination / 'sfc' / name, dirs_exist_ok=True)

    def replace(file, old, new):
        path = destination / 'sfc' / file
        text = path.read_text()
        if text.count(old) != 1:
            raise ValueError(f'Unexpected DSP scheduler source in {file}')
        path.write_text(text.replace(old, new))

    replace('dsp/dsp.hpp', '  auto main() -> void;', '  auto main() -> void;\n  auto catchUp(u64 smpClock) -> void;')
    replace('dsp/dsp.hpp', '  auto tick() -> void;', '''  // The next 24-clock operation in the DSP's 32-phase sample pipeline.
  unsigned phase = 0;
  auto advancePhase() -> void;''')
    source = (sfc / 'dsp/dsp.cpp').read_text()
    start = source.index('auto DSP::main() -> void {\n')
    end = source.index('auto DSP::sample(', start)
    body, tick = source[start:end].split('auto DSP::tick() -> void {\n')
    if tick.strip() != 'Thread::step(3 * 8);\n  Thread::synchronize(smp);\n}':
        raise ValueError('Unexpected DSP clock or synchronization target')
    phases = body.split('{\n', 1)[1].split('  tick();\n')
    if len(phases) != 33 or phases.pop().strip() != '}':
        raise ValueError('Expected 32 DSP phases ending at tick()')
    cases = '\n'.join(f'  case {i}:\n{ops.strip(chr(10))}\n    break;' for i, ops in enumerate(phases))
    replace('dsp/dsp.cpp', source[start:end], '''auto DSP::advancePhase() -> void {
  switch(phase) {
''' + cases + '''
  }
  phase = (phase + 1) % 32;
  Thread::step(3 * 8);
}

auto DSP::catchUp(u64 smpClock) -> void {
  // The original SMP enters only when the DSP is behind. DSP yields back only once it is ahead.
  if(!handle() || Thread::clock() >= smpClock || scheduler.synchronizing()) return;
  do advancePhase(); while(Thread::clock() <= smpClock);
}

auto DSP::main() -> void {
  // Keep the regular scheduler entry for synchronization outside normal frame execution.
  do {
    advancePhase();
    Thread::synchronize(smp);
  } while(phase);
}

''')
    replace('dsp/dsp.cpp', 'auto DSP::power(bool reset) -> void {',
            'auto DSP::power(bool reset) -> void {\n  phase = 0;')
    replace('smp/timing.cpp', '  Thread::synchronize(dsp);', '  dsp.catchUp(Thread::clock());')
    return destination
