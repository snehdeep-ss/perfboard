#include "TestBoards.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace perfboard::test_boards {

namespace {

// Set by tests/integration/CMakeLists.txt.
constexpr std::string_view k_repoRoot = PERFBOARD_REPO_ROOT;

// The tiers corpus.txt may use (the same list as scripts/corpus-boards.sh).
constexpr std::array<std::string_view, 4> k_tiers{"core", "extended", "stress", "edge"};

void CheckTier(const std::string_view tier, const std::string& where)
{
    if (std::find(k_tiers.begin(), k_tiers.end(), tier) == k_tiers.end()) {
        throw std::runtime_error(where + "unknown tier '" + std::string(tier) + "'");
    }
}

// "One-Air-Max" -> "OneAirMax": GoogleTest allows only letters, digits and '_' in names.
std::string TestName(const std::filesystem::path& path)
{
    std::string name;
    for (const char c : path.stem().string()) {
        if (std::isalnum(static_cast<unsigned char>(c)) != 0) {
            name += c;
        }
    }
    return name;
}

std::vector<TestBoard> AllTestBoards()
{
    const std::filesystem::path root(k_repoRoot);
    const std::filesystem::path listPath = root / "tests" / "boards" / "corpus.txt";
    std::ifstream list(listPath);
    if (!list) {
        throw std::runtime_error("can't read " + listPath.string());
    }
    std::vector<TestBoard> boards;
    std::string line;
    for (int lineNumber = 1; std::getline(list, line); ++lineNumber) {
        // Same rules as scripts/corpus-boards.sh: blank lines (even with spaces) and lines whose first
        // non-space character is '#' are skipped.
        std::istringstream fields(line);
        std::string tier;
        if (!(fields >> tier) || tier.front() == '#') {
            continue;
        }
        const std::string where = listPath.string() + ":" + std::to_string(lineNumber) + ": ";
        std::string path;
        std::string extra;
        if (!(fields >> path) || (fields >> extra)) {
            throw std::runtime_error(where + "expected '<tier> <path>'");
        }
        CheckTier(tier, where);
        TestBoard board{tier, root / path, TestName(path)};
        if (!std::filesystem::is_regular_file(board.path)) {
            throw std::runtime_error(where + "no such board: " + board.path.string());
        }
        boards.push_back(std::move(board));
    }
    return boards;
}

} // namespace

std::vector<TestBoard> LoadTestBoards(const std::initializer_list<std::string_view> tiers)
{
    for (const std::string_view tier : tiers) {
        CheckTier(tier, "LoadTestBoards: ");
    }
    std::vector<TestBoard> boards = AllTestBoards();
    std::erase_if(boards, [&tiers](const TestBoard& board) {
        return std::find(tiers.begin(), tiers.end(), board.tier) == tiers.end();
    });
    return boards;
}

TestBoard FindTestBoard(const std::string_view fileStem)
{
    const std::vector<TestBoard> boards = AllTestBoards();
    const auto it = std::find_if(boards.begin(), boards.end(), [fileStem](const TestBoard& board) {
        return board.path.stem() == fileStem;
    });
    if (it == boards.end()) {
        throw std::runtime_error("no board '" + std::string(fileStem) + "' in tests/boards/corpus.txt");
    }
    return *it;
}

std::filesystem::path RequestFile(const std::string_view fileName)
{
    return std::filesystem::path(k_repoRoot) / "tests" / "integration" / "requests" / fileName;
}

} // namespace perfboard::test_boards
