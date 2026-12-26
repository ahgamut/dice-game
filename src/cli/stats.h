#pragma once

namespace dice::cli {

// Regularized upper incomplete gamma function Q(a, x).
double gammaQ(double a, double x);

// P(X >= chi2) for a chi-square variable with `dof` degrees of freedom.
double chiSquarePValue(double chi2, int dof);

} // namespace dice::cli
