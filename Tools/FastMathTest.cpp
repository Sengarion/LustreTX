// Source/FastMath.h against the maths library. Non-zero exit if anything is less accurate than stated.
#include "../Source/FastMath.h"
#include <algorithm>
#include <cstdio>
#include <random>
using namespace lustre;
int main()
{
    std::mt19937_64 g (7); std::uniform_real_distribution<double> u (0, 1);
    double sat = 0, slope = 0, th = 0; bool edge = true;
    for (int i = 0; i < 2000000; ++i)
    {
        const double n = 1.0 + 9.0 * u (g);
        fast::V z, q, r; for (int j = 0; j < 2; ++j) z[j] = (u (g) < 0.5 ? -1 : 1) * std::pow (10.0, -12 + 15 * u (g));
        fast::knee (z, n, 1 / n, q, r);
        for (int j = 0; j < 2; ++j)
        {
            const double Q = 1 + std::exp2 (n * std::log2 (std::abs (z[j]))), R = std::exp2 (-std::log2 (Q) / n);
            sat = std::max (sat, std::abs (r[j] / R - 1)); slope = std::max (slope, std::abs (r[j] / q[j] / (R / Q) - 1));
        }
        const double x = (u (g) < 0.5 ? -1 : 1) * std::pow (10.0, -9 + 10 * u (g));
        th = std::max (th, std::abs (fast::tanh (x) / std::tanh (x) - 1));
    }
    fast::V z { 0.0, 1e-310 }, q, r; fast::knee (z, 3.0, 1.0 / 3, q, r);
    double q1, r1; fast::knee (-1e30, 3.0, 1.0 / 3, q1, r1);
    edge &= z[0] * r[0] == 0 && std::abs (r[1] - 1) < 1e-12 && std::abs (-1e30 * r1 + 1) < 1e-10 && fast::tanh (0) == 0 && std::isnan (fast::tanh (NAN));
    std::printf ("largest relative error: knee %.2e, slope %.2e, tanh %.2e; edge cases %s\n", sat, slope, th, edge ? "ok" : "FAIL");
    return ! (sat < 1e-12 && slope < 2e-12 && th < 1e-12 && edge);
}
