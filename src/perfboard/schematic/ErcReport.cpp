#include "perfboard/schematic/ErcReport.hpp"

#include <algorithm>
#include <map>
#include <tuple>
#include <utility>

namespace perfboard::schematic {

namespace {

// The fixed order of findings: by sheet, then type, place, items, message, severity and comment.
bool IsBefore(const ErcFinding& a, const ErcFinding& b)
{
    return std::tie(a.sheetPath, a.sheetUuidPath, a.type, a.xNm, a.yNm, a.items, a.message, a.severity,
                    a.exclusionComment) < std::tie(b.sheetPath, b.sheetUuidPath, b.type, b.xNm, b.yNm,
                                                   b.items, b.message, b.severity, b.exclusionComment);
}

// One count per type, sorted by type, errors and warnings apart.
std::vector<ErcCount> CountByType(const std::vector<ErcFinding>& findings)
{
    std::map<std::string, ErcCount> byType;
    for (const ErcFinding& finding : findings) {
        ErcCount& count = byType.try_emplace(finding.type, ErcCount{finding.type, 0, 0}).first->second;
        switch (finding.severity) {
        case ErcSeverity::k_Error:
            ++count.errors;
            break;
        case ErcSeverity::k_Warning:
            ++count.warnings;
            break;
        }
    }
    std::vector<ErcCount> counts;
    counts.reserve(byType.size());
    for (auto& [type, count] : byType) {
        counts.push_back(std::move(count));
    }
    return counts;
}

} // namespace

std::string_view ToString(const ErcSeverity severity) noexcept
{
    switch (severity) {
    case ErcSeverity::k_Error:
        return "error";
    case ErcSeverity::k_Warning:
        return "warning";
    }
    // Only reached if someone casts a raw number into ErcSeverity.
    return "unknown";
}

std::string_view ToString(const ErcItemKind kind) noexcept
{
    switch (kind) {
    case ErcItemKind::k_Pin:
        return "pin";
    case ErcItemKind::k_Symbol:
        return "symbol";
    case ErcItemKind::k_Field:
        return "field";
    case ErcItemKind::k_Label:
        return "label";
    case ErcItemKind::k_SheetPin:
        return "sheet_pin";
    case ErcItemKind::k_Sheet:
        return "sheet";
    case ErcItemKind::k_Other:
        return "other";
    }
    // Only reached if someone casts a raw number into ErcItemKind.
    return "unknown";
}

ErcReport MakeErcReport(std::vector<ErcFinding> allFindings, std::vector<std::string> disabledRules,
                        std::vector<ErcSkippedCheck> engineSkippedRules)
{
    ErcReport report;
    for (ErcFinding& finding : allFindings) {
        if (finding.isExcluded) {
            report.excludedFindings.push_back(std::move(finding));
            continue;
        }
        switch (finding.severity) {
        case ErcSeverity::k_Error:
            ++report.errors;
            break;
        case ErcSeverity::k_Warning:
            ++report.warnings;
            break;
        }
        report.findings.push_back(std::move(finding));
    }
    std::ranges::sort(report.findings, IsBefore);
    std::ranges::sort(report.excludedFindings, IsBefore);
    report.counts = CountByType(report.findings);
    report.excludedCounts = CountByType(report.excludedFindings);

    std::ranges::sort(disabledRules);
    report.disabledRules = std::move(disabledRules);
    std::ranges::sort(engineSkippedRules);
    report.engineSkippedRules = std::move(engineSkippedRules);
    return report;
}

} // namespace perfboard::schematic
