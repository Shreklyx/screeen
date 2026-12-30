// The pretended computer of the sound tests: its outputs, what a program plays on them, and which of Windows' calls do
// not work there (a local simulation, see windows.h here).
#pragma once

#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "windows.h"

namespace played {

/** An output: speakers, headphones. */
struct Output {
  std::string name = "Hangszóró";
  int rate = 48000, channels = 2, bits = 32;
  bool ieee = true;              // its format: floating point, or whole numbers of so many bits
  bool shorter = true;           // it has a period shorter than 10 ms (Windows 10's IAudioClient3)
  std::vector<double> tones;     // what a program plays there: the tone of each channel (0: silent); none: nothing plays
  bool signals = true;           // Windows signals the loopback's event (since Windows 10 1703)
  bool gone = false;             // unplugged
  bool stuck = false;            // it takes and gives nothing any more, without a word
  bool muted = false;            // its own volume is off,
  bool oursMuted = false;        // … or only the app's, in Windows' mixer
  std::map<std::string, HRESULT> fails; // the calls that do not work, by their names
  // what the app did there
  int opened = 0;                  // streams made,
  int listening = 0, playing = 0;  // … the ones that run now: loopbacks, and those the app plays something in
  int fasts = 0;                   // (of these: with the shorter period)
  std::vector<float> heard;        // what came out of the app itself (its first two channels), … at this rate
  int heardRate = 0;
};
using Place = std::shared_ptr<Output>;

struct Computer {
  std::mutex mu; // (over everything here)
  std::vector<Place> outputs;
  Place standard;       // the default one (none: the computer has no output now)
  bool service = true;  // Windows' sound service runs
  bool sound = true;    // it has one at all

  Place add(Output o);
  /** Another output is the default one from now on (none: there is none any more) – Windows tells the app. */
  void choose(Place now);
  /** Something of an output changes while it may be in use. */
  template <class Fn> void change(Fn fn) {
    std::lock_guard<std::mutex> l(mu);
    fn();
  }
  /** Nothing is left of it (between two tests). */
  void clear();
};
Computer& computer();

double nowMs();             // (monotonic)
void sleepMs(double ms);    // (as exact as the system can)

}  // namespace played
