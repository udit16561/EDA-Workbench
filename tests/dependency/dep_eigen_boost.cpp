// Eigen (linear algebra used for statistics/PCA) and Boost.Math (distributions
// for statistical tests), checked against independently known values.
#include <Eigen/Dense>
#include <boost/math/distributions/chi_squared.hpp>
#include <boost/math/distributions/normal.hpp>
#include <boost/math/distributions/students_t.hpp>
#include <boost/version.hpp>

#include <cmath>

#include "DepCheck.h"

using depcheck::check;

int main() {
    std::printf("Eigen %d.%d.%d, Boost %d.%d.%d\n", EIGEN_WORLD_VERSION, EIGEN_MAJOR_VERSION, EIGEN_MINOR_VERSION,
                BOOST_VERSION / 100000, BOOST_VERSION / 100 % 1000, BOOST_VERSION % 100);

    // Linear solve
    Eigen::Matrix3d A;
    A << 4, 1, 0, 1, 3, 1, 0, 1, 2;
    const Eigen::Vector3d b(1, 2, 3);
    const Eigen::Vector3d x = A.ldlt().solve(b);
    check((A * x - b).norm() < 1e-12, "LDLT solve residual < 1e-12");

    // Symmetric eigen-decomposition (the core of PCA): eigenvalues of [[2,1],[1,2]] are 1 and 3.
    Eigen::Matrix2d S;
    S << 2, 1, 1, 2;
    Eigen::SelfAdjointEigenSolver<Eigen::Matrix2d> es(S);
    check(std::abs(es.eigenvalues()(0) - 1.0) < 1e-12 && std::abs(es.eigenvalues()(1) - 3.0) < 1e-12,
          "self-adjoint eigenvalues {1, 3}");

    // SVD-based PCA on centred data with a known dominant direction.
    Eigen::MatrixXd X(5, 2);
    X << 1, 2, 2, 4, 3, 6, 4, 8, 5, 10;  // perfectly collinear: one component explains 100%
    Eigen::MatrixXd C = X.rowwise() - X.colwise().mean();
    Eigen::JacobiSVD<Eigen::MatrixXd> svd(C, Eigen::ComputeThinU | Eigen::ComputeThinV);
    const auto sv = svd.singularValues();
    const double explained = sv(0) * sv(0) / sv.squaredNorm();
    check(std::abs(explained - 1.0) < 1e-12, "PCA via SVD: first component explains 100% of collinear data");

    // Boost.Math distributions vs published constants.
    boost::math::normal_distribution<> n01;
    check(std::abs(boost::math::quantile(n01, 0.975) - 1.959963984540054) < 1e-12, "normal quantile(0.975) = 1.959963984540054");
    boost::math::students_t_distribution<> t10(10);
    check(std::abs(boost::math::quantile(t10, 0.975) - 2.228138851986274) < 1e-12, "Student t(10) quantile(0.975) = 2.228138851986274");
    boost::math::chi_squared_distribution<> c3(3);
    check(std::abs(boost::math::cdf(c3, 7.814727903251178) - 0.95) < 1e-12, "chi-squared(3) cdf(7.8147) = 0.95");
    return depcheck::finish("dep_eigen_boost");
}
