#include "perfboard/schematic/SExpression.hpp"

#include "perfboard/core/EngineException.hpp"

#include <cstddef>
#include <format>
#include <optional>
#include <utility>

namespace perfboard::schematic {

namespace {

bool IsSpace(const char c) noexcept
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
}

bool EndsAtom(const char c) noexcept
{
    return IsSpace(c) || c == '(' || c == ')' || c == '"';
}

// Reads the text left to right with an explicit stack of the lists still open (no recursion: the depth is the
// text's, not ours to trust).
class Parser
{
public:
    explicit Parser(const std::string_view text) : m_text(text) {}

    SNode Parse()
    {
        while (SkipSpace()) {
            const char c = m_text[m_pos];
            if (c == '(') {
                OpenList();
            } else if (c == ')') {
                CloseList();
            } else if (c == '"') {
                Place(ReadString());
            } else {
                Place(ReadAtom());
            }
        }
        if (!m_open.empty()) {
            Fail(std::format("the text ends inside a list opened on line {}", m_open.back().line));
        }
        if (!m_root) {
            Fail("expected a list in parentheses, found no text");
        }
        return std::move(*m_root);
    }

private:
    [[noreturn]] void Fail(const std::string& what) const
    {
        throw core::EngineException(core::ErrorCode::k_InvalidArgument,
                                    std::format("line {}: {}", m_line, what));
    }

    // Steps over blank space, counting lines; false at the end of the text.
    bool SkipSpace() noexcept
    {
        while (m_pos < m_text.size() && IsSpace(m_text[m_pos])) {
            m_line += m_text[m_pos] == '\n' ? 1 : 0;
            ++m_pos;
        }
        return m_pos < m_text.size();
    }

    void OpenList()
    {
        if (m_root) {
            Fail("expected the end of the text after the first list, found another '('");
        }
        if (std::cmp_greater_equal(m_open.size(), k_maxSExpressionDepth)) {
            Fail(std::format("lists nested deeper than {}", k_maxSExpressionDepth));
        }
        m_open.push_back(SNode{SNode::Kind::k_List, {}, {}, m_line});
        ++m_pos;
    }

    void CloseList()
    {
        if (m_open.empty()) {
            Fail("found ')' with no list open");
        }
        SNode done = std::move(m_open.back());
        m_open.pop_back();
        ++m_pos;
        if (m_open.empty()) {
            m_root = std::move(done);
        } else {
            m_open.back().children.push_back(std::move(done));
        }
    }

    // An atom or a string goes into the list that is open.
    void Place(SNode node)
    {
        if (m_open.empty()) {
            Fail(std::format("expected '(', found \"{}\" outside any list", node.text));
        }
        m_open.back().children.push_back(std::move(node));
    }

    SNode ReadString()
    {
        SNode node{SNode::Kind::k_String, {}, {}, m_line};
        ++m_pos; // the opening quote
        while (m_pos < m_text.size()) {
            const char c = m_text[m_pos++];
            if (c == '"') {
                return node;
            }
            if (c == '\n') {
                ++m_line;
            }
            node.text += c == '\\' ? ReadEscape() : c;
        }
        m_line = node.line;
        Fail("the text ends inside a string that starts here");
    }

    // The character a backslash stands for with the one after it.
    char ReadEscape()
    {
        if (m_pos >= m_text.size()) {
            Fail("the text ends inside a string, after a backslash");
        }
        const char c = m_text[m_pos++];
        switch (c) {
        case '"':
        case '\\':
            return c;
        case 'n':
            return '\n';
        case 'r':
            return '\r';
        case 't':
            return '\t';
        default:
            Fail(std::format(R"(unknown escape "\{}" in a string (known: \" \\ \n \r \t))", c));
        }
    }

    SNode ReadAtom()
    {
        const std::size_t start = m_pos;
        while (m_pos < m_text.size() && !EndsAtom(m_text[m_pos])) {
            ++m_pos;
        }
        return SNode{SNode::Kind::k_Atom, std::string(m_text.substr(start, m_pos - start)), {}, m_line};
    }

    std::string_view m_text;
    std::size_t m_pos = 0;
    std::int32_t m_line = 1;
    std::vector<SNode> m_open; // the lists still open, outermost first
    std::optional<SNode> m_root;
};

} // namespace

std::string_view SNode::GetHead() const noexcept
{
    if (kind != Kind::k_List || children.empty() || children.front().kind != Kind::k_Atom) {
        return {};
    }
    return children.front().text;
}

SNode ParseSExpression(const std::string_view text)
{
    return Parser(text).Parse();
}

} // namespace perfboard::schematic
