// How loud a tone is in what an output got: the middle one of its 50 ms pieces (where the viewers' buffer finds its place,
// the tone goes on elsewhere, which is no other loudness). For tones that have whole waves in 50 ms: 440 and 660 Hz do.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

namespace tone {

/** `v`: two channels, one sample of each after the other; `from`: the first moment that counts (samples of a channel). */
inline double level(const std::vector<float>& v, size_t channel, double hz, int rate, size_t from = 0) {
  const double pi = 3.14159265358979323846;
  std::vector<double> parts;
  const size_t piece = size_t(rate) / 20;
  for (; piece && from + piece <= v.size() / 2; from += piece) {
    double re = 0, im = 0;
    for (size_t i = 0; i < piece; ++i) {
      const double a = 2 * pi * hz * double(i) / rate;
      re += v[(from + i) * 2 + channel] * std::cos(a);
      im += v[(from + i) * 2 + channel] * std::sin(a);
    }
    parts.push_back(2 * std::sqrt(re * re + im * im) / double(piece));
  }
  if (parts.empty()) return 0;
  std::nth_element(parts.begin(), parts.begin() + long(parts.size() / 2), parts.end());
  return parts[parts.size() / 2];
}

}  // namespace tone
