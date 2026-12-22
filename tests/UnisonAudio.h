/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
#include <algorithm>
#include <cmath>
#include <vector>

namespace unison_test
{
// Narrowband power of a sustained C4, with a 40 ms Hann window every 10 ms at 48 kHz.
inline double dipDb(const std::vector<float> &mono, double hz = 261.625565)
{
    constexpr int window = 1920;
    constexpr double tau = 6.283185307179586;
    std::vector<double> a(window), b(window), level;
    for (int i = 0; i < window; ++i) {
        const double weight = 1.0 - std::cos(tau * i / window);
        a[i] = weight * std::cos(tau * i * hz / 48000.0);
        b[i] = weight * std::sin(tau * i * hz / 48000.0);
    }
    for (size_t t = 9600; t + window <= mono.size(); t += 480) {
        double x = 0.0, y = 0.0;
        for (size_t i = 0; i < window; ++i) {
            x += a[i] * mono[t + i];
            y += b[i] * mono[t + i];
        }
        level.push_back(x * x + y * y);
    }
    std::sort(level.begin(), level.end());
    return 10.0 * std::log10(level.at(level.size() / 20) / level.at(level.size() / 2));
}
} // namespace unison_test
