#pragma once
#include <algorithm>
#include <cmath>
#include <vector>
#include "SubsonicTaps.h"

namespace lustre {
// Subtract only the low end of (wet - linear). Asymmetric FIR keeps 50 ms
// of lookahead plus two 10 ms rate converters. Run the narrow 25–40 Hz
// transition near 1 kHz, with matched anti-alias and reconstruction filters.
class SubsonicGuard
{
    static constexpr int radius = 10, lookahead = 50;
    int step = 1, phase = 0, pos = 0;
    std::vector<double> anti, low, recent;
    struct Ring
    {
        std::vector<double> data;
        size_t head = 0;
        void reset() { head = 0; std::fill (data.begin(), data.end(), 0.0); }
        void push (double x) { if (!head) head = data.size(); data[--head] = x; }
        double dot (const std::vector<double>& h) const
        {
            double s = 0;
            size_t i = 0;
            for (size_t j = head; j < data.size(); ++j) s += data[j] * h[i++];
            for (size_t j = 0; j < head; ++j) s += data[j] * h[i++];
            return s;
        }
    } input, decimated;
    struct Pair { float wet, clean; };
    std::vector<Pair> delay;
    static std::vector<double> design (int n, double fc)
    {
        constexpr double pi = 3.141592653589793;
        std::vector<double> taps (size_t (2*n+1));
        double sum = 0;
        for (int i = -n; i <= n; ++i)
        {
            const double a = pi*i/n;
            const double w = 0.35875 + 0.48829*std::cos (a) + 0.14128*std::cos (2*a) + 0.01168*std::cos (3*a);
            const double t = w * (i ? std::sin (2*pi*fc*i)/(pi*i) : 2*fc);
            taps[size_t (n+i)] = t;
            sum += t;
        }
        for (auto& t : taps) t /= sum;
        return taps;
    }
public:
    int prepare (double rate)
    {
        step = std::max (1, int (std::floor (rate/1000)));
        anti = design (radius*step, 0.5/step);
        low.assign (std::begin (subsonicTaps), std::end (subsonicTaps));
        input.data.resize (anti.size());
        decimated.data.resize (low.size());
        recent.resize (2*radius+1);
        delay.resize (size_t ((lookahead+2*radius)*step));
        reset();
        return int (delay.size());
    }
    void reset()
    {
        phase = pos = 0;
        input.reset(); decimated.reset();
        std::fill (recent.begin(), recent.end(), 0.0);
        std::fill (delay.begin(), delay.end(), Pair{});
    }
    void process (float& wet, float& clean, float& residual) noexcept
    {
        input.push (double (wet) - clean);
        if (!phase)
        {
            decimated.push (input.dot (anti));
            std::move_backward (recent.begin(), recent.end()-1, recent.end());
            recent[0] = decimated.dot (low);
        }
        double sub = 0;
        for (size_t i = size_t (phase), j = 0; i < anti.size(); i += size_t (step))
            sub += anti[i] * recent[j++];
        if (++phase == step) phase = 0;
        auto& slot = delay[size_t (pos)];
        const Pair old = slot;
        slot = {wet, clean};
        if (++pos == int (delay.size())) pos = 0;
        clean = old.clean;
        wet = float (old.wet - step*sub);
        residual = wet - clean;
    }
};
}
