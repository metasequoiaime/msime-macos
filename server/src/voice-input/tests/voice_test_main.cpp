// Registry runner for the reference's TEST_CASE files that were compiled into its big server
// test executable (server/tests/src/main.cpp also needs the engine and dictionaries).
#include "tests/includes/test_framework.h"

#include <exception>
#include <iostream>

namespace test
{
std::vector<TestCase> &registry()
{
    static std::vector<TestCase> tests;
    return tests;
}

Registrar::Registrar(const char *name, std::function<void()> fn)
{
    registry().push_back({name, std::move(fn)});
}
} // namespace test

int main()
{
    int failures = 0;
    for (const auto &test_case : test::registry())
    {
        try
        {
            test_case.fn();
            std::cout << "[PASS] " << test_case.name << '\n';
        }
        catch (const std::exception &error)
        {
            ++failures;
            std::cerr << "[FAIL] " << test_case.name << ": " << error.what() << '\n';
        }
    }
    std::cout << test::registry().size() - failures << '/' << test::registry().size() << " passed\n";
    return failures == 0 ? 0 : 1;
}
