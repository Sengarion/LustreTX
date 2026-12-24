#include "../Source/ProgramFeedback.h"
#include <cstdio>
#include <initializer_list>
int main()
{
    using namespace lustre;
    const double knots[] {0.30,0.27,0.21,0.15,0.10,0.05,0.02};
    for (int i = 0; i <= 6; ++i)
        if (std::abs (nominalReturn (i/6.0) - knots[i]) > 1e-12) return 1;
    for (int i = 1; i <= 30; ++i)
        if (nominalReturn (i/30.0) >= nominalReturn ((i-1)/30.0)) return 2;
    for (int fs : {88200,96000,176400,192000,352800,384000})
    for (bool red : {false,true})
    {
        ProgramFeedback d;
        d.prepare (fs, red);
        d.reset (0.15);
        const double pivot = std::pow (10., (red ? -30. : -22.)/10.);
        for (int i = 0; i < fs; ++i)
        {
            const double last = d.gain();
            const double g = d.process (pivot,0.15);
            if (g > last || g < 0.15*0.55) return 3;
        }
        if (std::abs (d.gain() - 0.15*0.775) > 1e-9) return 4;
        ProgramFeedback next;
        next.prepare (2*fs, red);
        next.adopt (d);
        if (next.gain()!=d.gain() || next.attack>=d.attack) return 5;
        for (int i = 0; i < fs*2; ++i)
        {
            const double last = d.gain();
            if (d.process (0.,0.15) < last) return 6;
        }
        if (d.gain()<0.1499 || d.gain()>0.15) return 7;
        d.reset (0.30);
        for (int i = 0; i < fs; ++i)
        {
            const double g = d.process (100.,0.02);
            if (!std::isfinite (g) || g < 0.011 || g > 0.30) return 8;
        }
        if (d.gain()>0.01101) return 9;
    }
    std::puts ("Cashmere mapping, relaxation, rate changes, overload and recovery passed.");
}
