// GoogleTest itself: assertions, fixtures, parameterized and death-free tests run.
#include <gtest/gtest.h>

#include <vector>

TEST(GTestSelf, BasicAssertions) {
    EXPECT_EQ(2 + 2, 4);
    EXPECT_NEAR(0.1 + 0.2, 0.3, 1e-15);
    EXPECT_THROW(std::vector<int>{}.at(1), std::out_of_range);
}

class Fixture : public ::testing::Test {
protected:
    void SetUp() override { v = {3, 1, 2}; }
    std::vector<int> v;
};
TEST_F(Fixture, SetUpRuns) { EXPECT_EQ(v.size(), 3u); }

class Param : public ::testing::TestWithParam<int> {};
TEST_P(Param, Square) { EXPECT_EQ(GetParam() * GetParam() / GetParam(), GetParam()); }
INSTANTIATE_TEST_SUITE_P(Values, Param, ::testing::Values(1, 2, 3));
