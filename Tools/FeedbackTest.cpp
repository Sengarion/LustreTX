// Scalar closed-loop knee checks. Independent of JUCE and the audio host.
#include "../Source/KneeFeedback.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <initializer_list>

namespace
{
using lustre::KneePoint;

// F is monotone with F(0) = 0. The root of y - F(x + g(x-y))
// lies between 0 and F((1+g)x), including when a biased F crosses y=x.
// Bisect in output space without using derivatives or the solver's stop rule.
template <typename Eval>
double reference (double x, double gain, Eval eval)
{
    const long double end = eval (x * (1.0 + gain)).value;
    long double lo = std::min (0.0L, end), hi = std::max (0.0L, end);
    for (int i = 0; i < 100; ++i)
    {
        const long double y = (lo + hi) / 2;
        if (y == lo || y == hi) break;
        const double input = static_cast<double> (x + gain * (x - y));
        if (y < eval (input).value) lo = y;
        else hi = y;
    }
    return static_cast<double> ((lo + hi) / 2);
}

struct Checks
{
    int count = 0, failures = 0;
    double worst = 0;

    template <typename Eval>
    void sweep (const char* name, Eval eval)
    {
        for (double gain : { 0.0, 1.0e-6, 0.05, 0.2, 0.35, 0.5 })
            for (double magnitude : { 0.0, 1.0e-12, 1.0e-6, 0.001, 0.03, 0.1, 0.25,
                                      0.5, 0.75, 0.95, 1.0, 1.05, 1.5, 2.0, 4.0, 16.0, 128.0 })
                for (double x : { -magnitude, magnitude })
                {
                    const auto result = lustre::solveKneeFeedback (x, gain, eval);
                    const double expected = gain == 0 ? eval (x).value : reference (x, gain, eval);
                    const double error = std::abs (result.value - expected) / (1 + magnitude);
                    worst = std::max (worst, error);
                    ++count;
                    if (result.converged && std::isfinite (error) && error <= 2.0e-9
                        && (gain != 0 || result.value == expected)) continue;
                    if (++failures <= 10)
                        std::fprintf (stderr, "%s x=%g g=%g got=%.16g expected=%.16g converged=%d\n",
                                      name, x, gain, result.value, expected, int (result.converged));
                }
    }
};
}

int main()
{
    Checks checks;
    checks.sweep ("unity", [] (double x) { return KneePoint { x, 1.0 }; });
    checks.sweep ("tanh", [] (double x)
    {
        const double t = std::tanh (x);
        return KneePoint { t, 1.0 - t * t };
    });

    // Use pow rather than the engine's log2/exp2 implementation. Subtract
    // the quiescent output and normalize the small-signal slope to unity.
    for (double n : { 1.5, 2.3, 3.6, 8.0 })
    {
        const auto raw = [n] (double z)
        {
            const double q = 1.0 + std::pow (std::abs (z), n);
            const double r = std::pow (q, -1.0 / n);
            return KneePoint { z * r, r / q };
        };
        for (double bias : { -0.18, 0.0, 0.05, 0.3 })
        {
            const auto base = raw (bias);
            for (double drive : { 0.05, 1.0, 4.0 })
                checks.sweep ("normalized knee", [=] (double x)
                {
                    const auto p = raw (drive * x + bias);
                    return KneePoint { (p.value - base.value) / (drive * base.slope),
                                       p.slope / base.slope };
                });
        }
    }
    std::printf ("%d feedback cases, %d failures, worst scaled error %.3g\n",
                 checks.count, checks.failures, checks.worst);
    return checks.failures ? 1 : 0;
}
