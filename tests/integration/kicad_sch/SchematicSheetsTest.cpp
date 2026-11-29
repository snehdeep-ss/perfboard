// SchematicSheets (M8b-T8): a picture and ERC of a project never depend on the worker's working folder.
// KiCad's demo interf_u names its own drawing sheet by a relative path (pagelayout_logo.kicad_wks); it is
// found in the project's folder whatever folder the worker runs in.

#include "perfboard/kicad_sch/SchematicSheets.hpp"

#include "DemoProject.hpp"
#include "perfboard/kicad_sch/SchematicErc.hpp"
#include "perfboard/kicad_sch/SchematicLoader.hpp"
#include "perfboard/schematic/ErcJson.hpp"

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <sstream>
#include <string>
#include <vector>

namespace perfboard::test_schematics {
namespace {

namespace fs = std::filesystem;

// Runs in `folder` while it lives, then goes back.
class WorkingFolder
{
public:
    explicit WorkingFolder(const fs::path& folder) : m_before(fs::current_path())
    {
        fs::current_path(folder);
    }
    ~WorkingFolder()
    {
        std::error_code ignored;
        fs::current_path(m_before, ignored);
    }
    WorkingFolder(const WorkingFolder&) = delete;
    WorkingFolder& operator=(const WorkingFolder&) = delete;
    WorkingFolder(WorkingFolder&&) = delete;
    WorkingFolder& operator=(WorkingFolder&&) = delete;

private:
    fs::path m_before;
};

// A small drawing sheet of the test's own, named by the project with a relative path.
constexpr const char* k_frame = R"((page_layout
  (setup (textsize 1.5 1.5)(linewidth 0.15)(textlinewidth 0.15)
  (left_margin 10)(right_margin 10)(top_margin 10)(bottom_margin 10))
  (rect (name rect1:Rect) (start 110 34) (end 2 2))
  (tbtext "perfboard frame" (name text1:Text) (pos 60 20) (font (size 3 3)))
)
)";

// Every line of an SVG that draws (a path's points), sorted.
std::vector<std::string> PathLines(const std::string& svg)
{
    std::vector<std::string> lines;
    std::istringstream in(svg);
    std::string line;
    while (std::getline(in, line)) {
        if (line.starts_with("<path d=") || line.starts_with("M") || line.starts_with("L")) {
            lines.push_back(line);
        }
    }
    std::ranges::sort(lines);
    return lines;
}

TEST(SchematicSheetsTest, APictureAndErcDoNotDependOnTheWorkingFolder)
{
    const DemoProject demo("ecc83");
    const fs::path project = demo.GetFolderConst() / "ecc83-pp.kicad_pro";
    std::string settings = ReadFile(project);
    // The schematic's key, the one with a comma after it (the board's is the last of its block).
    const std::string key = R"("page_layout_descr_file": "",)";
    const std::size_t at = settings.find(key);
    ASSERT_NE(at, std::string::npos);
    settings.replace(at, key.size(), R"("page_layout_descr_file": "frame.kicad_wks",)");
    std::ofstream(project, std::ios::binary | std::ios::trunc) << settings;
    std::ofstream(demo.GetFolderConst() / "frame.kicad_wks", std::ios::binary) << k_frame;
    const fs::path elsewhere = demo.Beside("elsewhere");
    fs::create_directories(elsewhere);
    kicad_sch::SchematicLoader loader(demo.GetFolderConst() / "ecc83-pp.kicad_sch");
    // KiCad's SVG plotter writes the same strokes in another grouping and order from one picture to the next
    // (seen on the build machine, M8b-T8): so the pictures are compared by their sorted path lines, which
    // hold every stroke drawn, the drawing sheet's too.
    std::vector<std::string> inProject;
    {
        const WorkingFolder here(demo.GetFolderConst());
        inProject =
            PathLines(kicad_sch::PlotSheet(loader.GetSchematic(), "/", true, 0, demo.Beside("plot-1")).bytes);
    }
    std::vector<std::string> inElsewhere;
    std::string ercElsewhere;
    {
        const WorkingFolder there(elsewhere);
        inElsewhere =
            PathLines(kicad_sch::PlotSheet(loader.GetSchematic(), "/", true, 0, demo.Beside("plot-2")).bytes);
        ercElsewhere = schematic::ToErcJson(kicad_sch::RunErc(loader));
        kicad_sch::RemoveErcMarkers(loader);
    }
    const WorkingFolder here(demo.GetFolderConst());
    const std::string ercInProject = schematic::ToErcJson(kicad_sch::RunErc(loader));
    EXPECT_GT(inProject.size(), 100U);
    // Not EXPECT_EQ: GoogleTest's diff of two big lists takes gigabytes. The counts are enough to see.
    EXPECT_TRUE(inElsewhere == inProject)
        << "the picture depends on the working folder: " << inProject.size()
        << " path lines in the project's folder, " << inElsewhere.size() << " elsewhere";
    EXPECT_TRUE(ercElsewhere == ercInProject) << "ERC depends on the working folder";
    EXPECT_FALSE(fs::exists(demo.Beside("plot-1"))); // the scratch folders are removed
}

} // namespace
} // namespace perfboard::test_schematics
