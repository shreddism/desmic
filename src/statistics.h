// The functions behind probability distributions and tests.
#pragma once

namespace desmic {

// Which one an Op::Statistic calculates, with the arguments that it takes. The inverse ones give the
// position where the cdf reaches p; for whole numbers, the first where it's at least that.
enum class Statistic {
    LnGamma,         // (x)
    NormalCdf,       // (z)
    NormalInverse,   // (p)
    GammaCdf,        // (shape, x)
    GammaUpper,      // (shape, x): 1 - GammaCdf, but accurate where that's close to 1
    GammaInverse,    // (shape, p)
    TCdf,            // (t, degrees of freedom)
    TInverse,        // (p, degrees of freedom)
    BinomialPdf,     // (k, n, probability)
    BinomialCdf,     // (k, n, probability)
    BinomialInverse, // (p, n, probability)
    PoissonPdf,      // (k, mean)
    PoissonCdf,      // (k, mean)
    PoissonInverse,  // (p, mean)
};

double statistic(Statistic which, double a, double b, double c);

} // namespace desmic
