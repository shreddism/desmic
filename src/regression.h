// Finds the parameters that make residuals as small as possible.
#pragma once
#include <functional>
#include <vector>

namespace desmic {

struct Fit {
    std::vector<double> parameters;
    double error = 0; // sum of the squared residuals
    bool found = false;
};

using Residuals = std::function<void(const std::vector<double>& parameters, std::vector<double>& out)>;

// `cost` is roughly how many operations it takes to get the residuals once.
Fit fit(const Residuals& residuals, std::size_t parameters, std::size_t cost);

} // namespace desmic
