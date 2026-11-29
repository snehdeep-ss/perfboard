// TestBoards: reads the test-board list (tests/boards/corpus.txt) for the integration tests, and names the
// request files in tests/integration/requests/.
//
// The same list feeds scripts/smoke.sh and scripts/bench.sh, so every tool uses the same boards.
// Each line is "<tier> <path>", the path relative to the repo root; see the file itself.
//
// No KiCad here: listing the tests (--gtest_list_tests) reads this list but never starts KiCad.

#pragma once

#include <filesystem>
#include <initializer_list>
#include <ostream>
#include <string>
#include <string_view>
#include <vector>

namespace perfboard::test_boards {

struct TestBoard
{
    std::string tier;           // "core", "extended", "stress" or "edge"
    std::filesystem::path path; // absolute
    std::string name;           // the file name without extension, letters and digits only (a test name)
};

// How GoogleTest shows a board in its messages: the path.
inline void PrintTo(const TestBoard& board, std::ostream* out)
{
    *out << board.path.string();
}

// The boards of the given tiers, in file order. Throws std::runtime_error if the list can't be read,
// a line is malformed or a board file is missing: a broken list must fail the tests, not skip them.
[[nodiscard]] std::vector<TestBoard> LoadTestBoards(std::initializer_list<std::string_view> tiers);

// The board whose file name without extension is `fileStem` (any tier). Throws std::runtime_error if
// the list has none.
[[nodiscard]] TestBoard FindTestBoard(std::string_view fileStem);

// The path of a request file in tests/integration/requests/ (it isn't checked to exist).
[[nodiscard]] std::filesystem::path RequestFile(std::string_view fileName);

} // namespace perfboard::test_boards
