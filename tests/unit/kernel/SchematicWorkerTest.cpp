// SchematicWorker (M8b-T8): the pipe protocol's envelope, with shell programs standing in for
// `perfboard-schematic serve-pipe` (each gets "serve-pipe" as its first argument and ignores it).

#include "perfboard/kernel/SchematicWorker.hpp"

#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

namespace perfboard::kernel {
namespace {

// A worker program from a shell script, in a temporary file removed at the end.
class FakeWorker
{
public:
    explicit FakeWorker(const std::string& script)
    {
        std::string path = (std::filesystem::temp_directory_path() / "perfboard-fake-worker-XXXXXX").string();
        const int fd = mkstemp(path.data());
        static_cast<void>(close(fd));
        m_path = path;
        std::ofstream(m_path) << "#!/bin/sh\n" << script << '\n';
        std::filesystem::permissions(m_path, std::filesystem::perms::owner_all);
    }
    ~FakeWorker()
    {
        std::error_code ignored;
        std::filesystem::remove(m_path, ignored);
    }
    FakeWorker(const FakeWorker&) = delete;
    FakeWorker& operator=(const FakeWorker&) = delete;
    FakeWorker(FakeWorker&&) = delete;
    FakeWorker& operator=(FakeWorker&&) = delete;

    [[nodiscard]] const std::filesystem::path& GetPathConst() const noexcept { return m_path; }

private:
    std::filesystem::path m_path;
};

// Answers every request with its own id: ok with {"echo": <method>} for any method but "fail" (the
// worker's own refusal) and "crash" (an INTERNAL answer, then the end, as the real worker does).
constexpr const char* k_answering = R"SH(while IFS= read -r line; do
  id=$(printf '%s' "$line" | sed 's/.*"id":\([0-9]*\).*/\1/')
  method=$(printf '%s' "$line" | sed 's/.*"method":"\([a-z_]*\)".*/\1/')
  case "$method" in
    quit) printf '{"id":%s,"method":"quit","ok":true,"result":{}}\n' "$id"; exit 0 ;;
    fail) printf '{"id":%s,"method":"fail","ok":false,"error":{"code":"UNKNOWN_SHEET","message":"m","hint":"h"}}\n' "$id" ;;
    crash) printf '{"id":%s,"method":"crash","ok":false,"error":{"code":"INTERNAL","message":"bug","hint":""}}\n' "$id"; exit 1 ;;
    *) printf '{"id":%s,"method":"%s","ok":true,"result":{"echo":"%s"}}\n' "$id" "$method" "$method" ;;
  esac
done)SH";

TEST(SchematicWorkerTest, ACallSendsItsMethodAndGetsItsResult)
{
    const FakeWorker program(k_answering);
    SchematicWorker worker(program.GetPathConst());
    const WorkerCallResult first = worker.Call("sheet", R"({"sheet":"/"})");
    ASSERT_TRUE(first.IsOk()) << first.error.message;
    EXPECT_EQ(first.resultJson.value_or(""), R"({"echo":"sheet"})");
    const WorkerCallResult refused = worker.Call("fail", "{}");
    ASSERT_FALSE(refused.IsOk());
    EXPECT_FALSE(refused.IsWorkerLost());
    EXPECT_EQ(refused.error.code, "UNKNOWN_SHEET");
    EXPECT_EQ(refused.error.hint, "h");
    EXPECT_TRUE(worker.IsAlive()); // a refusal is the request's own
    worker.Stop();
    EXPECT_FALSE(worker.IsAlive());
}

TEST(SchematicWorkerTest, AnInternalAnswerEndsTheSession)
{
    const FakeWorker program(k_answering);
    SchematicWorker worker(program.GetPathConst());
    const WorkerCallResult crashed = worker.Call("crash", "{}");
    EXPECT_EQ(crashed.error.code, "INTERNAL");
    EXPECT_FALSE(worker.IsAlive());
    const WorkerCallResult after = worker.Call("sheet", "{}");
    EXPECT_EQ(after.error.code, error_code::k_workerDied);
    EXPECT_TRUE(after.IsWorkerLost());
}

TEST(SchematicWorkerTest, AWorkerThatDiesGivesWorkerDiedEveryTime)
{
    const FakeWorker program("read -r line; kill -9 $$");
    SchematicWorker worker(program.GetPathConst());
    const WorkerCallResult died = worker.Call("erc", "{}");
    EXPECT_EQ(died.error.code, error_code::k_workerDied);
    EXPECT_NE(died.error.message.find("signal"), std::string::npos) << died.error.message;
    EXPECT_FALSE(died.error.hint.empty());
    EXPECT_EQ(worker.Call("erc", "{}").error.code, error_code::k_workerDied);
}

TEST(SchematicWorkerTest, AWorkerMarkedLostIsStoppedAndEveryCallSaysSo)
{
    const FakeWorker program(k_answering);
    SchematicWorker worker(program.GetPathConst());
    worker.MarkLost("an answer the engine can't read");
    EXPECT_FALSE(worker.IsAlive());
    const WorkerCallResult after = worker.Call("sheet", "{}");
    EXPECT_EQ(after.error.code, error_code::k_workerDied);
    EXPECT_EQ(after.error.message, "an answer the engine can't read");
    EXPECT_EQ(after.error.hint, k_workerLostHint);
}

TEST(SchematicWorkerTest, ATimeOutStopsTheWorker)
{
    const FakeWorker program("read -r line; sleep 30");
    SchematicWorker worker(program.GetPathConst());
    EXPECT_EQ(worker.Call("render", "{}", 200).error.code, error_code::k_workerTimeout);
    EXPECT_FALSE(worker.IsAlive());
    EXPECT_EQ(worker.Call("render", "{}").error.code, error_code::k_workerDied);
}

TEST(SchematicWorkerTest, AnAnswerForAnotherRequestOrNotJsonStopsTheWorker)
{
    for (const std::string& script :
         std::vector<std::string>{R"(read -r line; echo '{"id":99,"ok":true,"result":{}}'; sleep 30)",
                                  "read -r line; echo 'not json'; sleep 30"}) {
        const FakeWorker program(script);
        SchematicWorker worker(program.GetPathConst());
        EXPECT_EQ(worker.Call("erc", "{}").error.code, error_code::k_workerBadAnswer) << script;
        EXPECT_FALSE(worker.IsAlive());
    }
}

TEST(SchematicWorkerTest, ARequestOverTheLimitIsNeverSent)
{
    const FakeWorker program(k_answering);
    SchematicWorker worker(program.GetPathConst());
    const std::string big = R"({"text":")" + std::string(SchematicWorker::k_maxRequestBytes, 'x') + R"("})";
    EXPECT_EQ(worker.Call("apply", big).error.code, error_code::k_requestTooBig);
    EXPECT_EQ(worker.Call("apply", "{\"a\":\n1}").error.code, error_code::k_requestNotOneLine);
    EXPECT_TRUE(worker.IsAlive());
    EXPECT_TRUE(worker.Call("journal", "{}").IsOk());
}

} // namespace
} // namespace perfboard::kernel
