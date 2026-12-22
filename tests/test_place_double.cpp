#include "../src/shared/place_double_policy.hpp"
#include <cassert>

int main() {
    using P = gciv::policy::PlaceDoublePolicy;
    assert((P::Pair({{0, 0, 0}}, {{0.4f, 0, 0}}) == std::vector<int>{0}));
    assert((P::Pair({{0, 0, 0}}, {{3, 0, 0}}) == std::vector<int>{-1}));   // somebody else
    assert((P::Pair({{0, 0, 0}}, {{0, 0, 3}}) == std::vector<int>{-1}));   // a floor above
    assert((P::Pair({{0, 0, 0}, {1, 0, 0}}, {{1, 0, 0}}) == std::vector<int>{-1, 0})); // the nearest, one each
    assert((P::Pair({{0, 0, 0}, {1, 0, 0}}, {{0.9f, 0, 0}, {0.1f, 0, 0}}) == std::vector<int>{1, 0}));
    assert(P::Pair({}, {{0, 0, 0}}).empty());
}
