"""The engine behind the adapter: a `perfboard-engine serve` process and an async gRPC client for it (D1-T16).

The adapter starts its own `serve` on a private Unix socket (a fresh folder only this user can read) and stops
it when the adapter ends; `--engine <address>` connects to a running one instead (the user's answer to D1-T16
Q2). The engine is started with `setpriv --pdeathsig TERM`, so it stops even if the adapter is killed. Its
output goes to a log file in that folder, never to the adapter's stdout, which carries the MCP messages.

Every engine API type comes from the code generated from `proto/` (scripts/mcp-setup.sh); nothing is written
by hand (CODING_STANDARD section 5). A failed call becomes an `EngineError` with the engine's own error code
and hint (its `ErrorInfo`, sent in the call's trailing metadata).
"""

from __future__ import annotations

import asyncio
import contextlib
import os
import shutil
import subprocess
import tempfile
import time
from collections.abc import AsyncIterator, Awaitable, Sequence
from pathlib import Path

import grpc
from perfboard.engine.v2 import perfboard_engine_pb2 as pb
from perfboard.engine.v2 import perfboard_engine_pb2_grpc as pb_grpc

# The trailing metadata key the engine puts its ErrorInfo under (src/perfboard/api/GrpcErrors.hpp).
ERROR_METADATA_KEY = "perfboard-error-bin"
# KiCad starts in about 2 s; a cold disk can take longer.
START_TIMEOUT_S = 60.0
# Pictures and DRC reports can be a few MB.
MAX_MESSAGE_BYTES = 64 * 1024 * 1024


class EngineError(Exception):
    """A call the engine refused or failed, with its error code and a hint for the AI."""

    def __init__(self, code: str, message: str, hint: str = "") -> None:
        super().__init__(f"{code}: {message}" + (f" (hint: {hint})" if hint else ""))
        self.code = code
        self.message = message
        self.hint = hint

    @classmethod
    def from_rpc(cls, error: grpc.aio.AioRpcError) -> EngineError:
        """The engine's ErrorInfo if it sent one, else the gRPC status."""
        for key, value in error.trailing_metadata() or ():
            if key == ERROR_METADATA_KEY and isinstance(value, bytes):
                info = pb.ErrorInfo.FromString(value)
                return cls(info.code, info.message, info.hint)
        return cls(error.code().name, error.details() or "the engine call failed")


def repo_root() -> Path:
    """The repo this adapter lives in (adapters/mcp/src/perfboard_mcp/ is four folders below it)."""
    return Path(__file__).resolve().parents[4]


def default_engine_binary() -> Path:
    """The engine scripts/build.sh makes: <repo>/build/Release/bin/perfboard-engine. If the environment names
    another one in PERFBOARD_ENGINE, that one: long runs (a count sheet, a route bar) use a kept copy of the
    engine, so a build beside them can't swap the program under them (M7b). Keep such a copy under
    build/Release/ (KiCad looks upward from the program for its settings files), and unset the variable before
    the tests."""
    named = os.environ.get("PERFBOARD_ENGINE")
    if named:
        return Path(named).resolve()  # a relative name is read from the caller's folder
    return repo_root() / "build" / "Release" / "bin" / "perfboard-engine"


def chosen_engine_binary(given: str | None) -> tuple[Path, str]:
    """The engine a sub-command uses (`--engine-binary`, else `default_engine_binary()`), and the words to
    print for it (`doctor`, `--version`): the path as the user gave it (on the command line or in
    PERFBOARD_ENGINE), or a plain phrase for the repo's build, never a longer path of this machine."""
    if given is not None:
        return Path(given), given
    named = os.environ.get("PERFBOARD_ENGINE")
    if named:
        return default_engine_binary(), f"the engine PERFBOARD_ENGINE names, {named}"
    return default_engine_binary(), "the repo's build/Release/bin/perfboard-engine"


class EngineProcess:
    """A `perfboard-engine serve` started by the adapter, on a socket in its own private folder."""

    def __init__(self, binary: Path, board_root: Path, extra_args: Sequence[str] = ()) -> None:
        """`extra_args` go after serve's own (M7b-T9: `--loom-cross-check` for the count sheet)."""
        if not binary.is_file():
            raise EngineError(
                "ENGINE_MISSING", f"no engine at {binary}", "build it first: scripts/build.sh in the repo"
            )
        self._folder = Path(tempfile.mkdtemp(prefix="perfboard-mcp-"))
        self._socket = self._folder / "engine.sock"
        self.address = f"unix:{self._socket}"
        self._log_path = self._folder / "engine.log"
        command = [
            str(binary), "serve", "--board-root", str(board_root), "--listen", self.address, *extra_args,
        ]  # fmt: skip
        if shutil.which("setpriv") is not None:
            command = ["setpriv", "--pdeathsig", "TERM", *command]
        try:
            with self._log_path.open("wb") as log:
                self._process = subprocess.Popen(
                    command, stdin=subprocess.DEVNULL, stdout=log, stderr=subprocess.STDOUT
                )
        except OSError:
            shutil.rmtree(self._folder, ignore_errors=True)
            raise

    def is_running(self) -> bool:
        return self._process.poll() is None

    async def wait_ready(self) -> None:
        """Until the socket file is there; an engine that stops or takes too long is an EngineError."""
        deadline = time.monotonic() + START_TIMEOUT_S
        while not self._socket.exists():
            if not self.is_running():
                raise EngineError("ENGINE_STOPPED", "the engine stopped while starting", self.log_tail())
            if time.monotonic() > deadline:
                raise EngineError("ENGINE_TIMEOUT", "the engine didn't start in time", self.log_tail())
            await asyncio.sleep(0.1)

    def log_tail(self, lines: int = 5) -> str:
        try:
            text = self._log_path.read_text(errors="replace")
        except OSError:
            return ""
        return " | ".join(text.strip().splitlines()[-lines:])

    def stop(self) -> None:
        """SIGTERM, then SIGKILL after 10 s; the private folder is removed either way."""
        if self.is_running():
            self._process.terminate()
            try:
                self._process.wait(timeout=10)
            except subprocess.TimeoutExpired:
                self._process.kill()
                self._process.wait()
        shutil.rmtree(self._folder, ignore_errors=True)


async def _unary[T](call: Awaitable[T]) -> T:
    """A call's answer, or its failure as EngineError."""
    try:
        return await call
    except grpc.aio.AioRpcError as error:
        raise EngineError.from_rpc(error) from error


class Engine:
    """An async gRPC client for one engine: the calls the tools need, a failure raised as EngineError."""

    def __init__(self, address: str, max_message_bytes: int = MAX_MESSAGE_BYTES) -> None:
        """`max_message_bytes`: a check run on the stress boards asks for more (a board file over 64 MB), with
        the engine's `--max-message-mb` to match."""
        self._channel = grpc.aio.insecure_channel(
            address,
            options=[
                ("grpc.max_receive_message_length", max_message_bytes),
                ("grpc.max_send_message_length", max_message_bytes),
            ],
        )
        self._stub = pb_grpc.EngineServiceStub(self._channel)  # on an aio channel: the async stub

    async def wait_ready(self, timeout_s: float) -> None:
        """Until the engine answers on its socket."""
        try:
            await asyncio.wait_for(self._channel.channel_ready(), timeout_s)
        except TimeoutError as error:
            raise EngineError("ENGINE_TIMEOUT", "the engine doesn't answer on its socket") from error

    async def close(self) -> None:
        await self._channel.close()

    async def open_session(self, board: Path) -> pb.SessionInfo:
        request = pb.OpenSessionRequest(kicad_project_path=str(board))
        return (await _unary(self._stub.OpenSession(request))).session_info

    async def close_session(self, session_id: str) -> None:
        with contextlib.suppress(EngineError):  # already gone is fine
            request = pb.CloseSessionRequest(session_ref=pb.SessionRef(session_id=session_id))
            await _unary(self._stub.CloseSession(request))

    async def journal(self, session_id: str) -> bytes:
        """The session's journal, exactly the line `perfboard-engine run` prints (what `replay` reads)."""
        request = pb.GetJournalRequest(session_ref=pb.SessionRef(session_id=session_id))
        return (await _unary(self._stub.GetJournal(request))).journal_blob.journal_json

    async def session_info(self, session_id: str) -> pb.SessionInfo:
        request = pb.GetSessionInfoRequest(session_ref=pb.SessionRef(session_id=session_id))
        return (await _unary(self._stub.GetSessionInfo(request))).session_info

    async def query(self, request: pb.QueryRequest) -> pb.QueryResponse:
        return await _unary(self._stub.Query(request))

    async def apply(self, transaction: pb.Transaction) -> pb.ApplyResult:
        return (await _unary(self._stub.Apply(pb.ApplyRequest(transaction=transaction)))).apply_result

    async def undo(self, request: pb.UndoRequest) -> pb.ApplyResult:
        return (await _unary(self._stub.Undo(request))).apply_result

    async def run_drc(
        self,
        branch: pb.BranchRef,
        max_findings_per_type: int = 0,
        items: Sequence[pb.ItemRef] = (),
    ) -> pb.CheckReport:
        """A full DRC, or with `items` (M5-T8b) a scoped DRC of those parts: its report lists the types it
        didn't check (CheckReport.types_not_checked)."""
        request = pb.RunDrcRequest(branch=branch, max_findings_per_type=max_findings_per_type)
        if items:
            request.items.items.extend(items)
        else:
            request.full = True
        return (await _unary(self._stub.RunDrc(request))).check_report

    async def analyze(self, request: pb.AnalyzeRequest) -> pb.AnalyzeResult:
        """The physics estimates (M5-T18): power loops, return path, too thin, on the board at the head; reads
        only. A kind not built, or a scope the engine can't take, is an EngineError with its hint."""
        return (await _unary(self._stub.Analyze(request))).analyze_result

    async def open_schematic(self, name: str = "", project: Path | None = None) -> pb.SessionInfo:
        """A schematic session (M8b-T8): a new, empty project whose saved files get `name`, or the KiCad
        project at `project` opened read only (inside the engine's root)."""
        if project is not None:
            request = pb.OpenSessionRequest(schematic_project_path=str(project))
        else:
            request = pb.OpenSessionRequest(new_schematic=pb.NewSchematic(name=name))
        return (await _unary(self._stub.OpenSession(request))).session_info

    async def apply_schematic(self, transaction: pb.SchematicTransaction) -> pb.ApplyResult:
        """A schematic transaction (M8b-T8): a refusal is a normal answer (committed false)."""
        request = pb.ApplySchematicRequest(schematic_transaction=transaction)
        return (await _unary(self._stub.ApplySchematic(request))).apply_result

    async def layout_schematic(self, branch: pb.BranchRef, sheets: Sequence[str]) -> pb.ApplyResult:
        """The re-layout of a schematic (M8b2-T8): the named sheets ("/" the root page; none: every page) laid
        out again at once, one revision; a refusal is a normal answer (committed false)."""
        request = pb.LayoutSchematicRequest(branch=branch, sheets=list(sheets))
        return (await _unary(self._stub.LayoutSchematic(request))).apply_result

    async def run_erc(self, branch: pb.BranchRef) -> pb.CheckReport:
        """KiCad's ERC of the schematic at the head (M8b-T8), as `kicad-cli sch erc --severity-all` does."""
        return (await _unary(self._stub.RunErc(pb.RunErcRequest(branch=branch)))).check_report

    async def render(self, request: pb.RenderRequest) -> pb.RenderResponse:
        return await _unary(self._stub.Render(request))

    async def calculate(self, request: pb.CalculateRequest) -> pb.CalculateResponse:
        """A calculator run (SK-T7): no session, no board."""
        return await _unary(self._stub.Calculate(request))

    async def export_kicad(
        self, branch: pb.BranchRef, kicad_target: str = "", accept_loss: bool = False
    ) -> pb.ExportResponse:
        """The board at the head as KiCad files (D1-T17d: the board, its project and rules file), in `files`
        by name; with `kicad_target` ("9.0", "10.0") also the same for that older KiCad, made by KiCad's own
        downgrade, or why not, in `downgrade` (L1-T3). On a schematic session the same for the schematic's
        sheets and project file (M8b3-T6). `accept_loss` (KiCad's --force) writes the older files with KiCad's
        losses: save_board and save_schematic pass it only after the user agreed to the losses a refusal
        named (B489), and the round-trip check uses it (d1demo/roundtrip.py)."""
        request = pb.ExportRequest(
            branch=branch, formats=["kicad"], kicad_target=kicad_target, accept_loss=accept_loss
        )
        return await _unary(self._stub.Export(request))

    async def place(self, job: pb.PlacementJob) -> AsyncIterator[pb.JobEvent]:
        """The placement job's events: progress, then one `done` (or an error)."""
        try:
            async for response in self._stub.OptimizePlacement(
                pb.OptimizePlacementRequest(placement_job=job)
            ):
                yield response.job_event
        except grpc.aio.AioRpcError as error:
            raise EngineError.from_rpc(error) from error

    async def route(self, job: pb.RouteJob) -> AsyncIterator[pb.JobEvent]:
        """The route job's events: progress, then one `done` (or an error)."""
        try:
            async for response in self._stub.Route(pb.RouteRequest(route_job=job)):
                yield response.job_event
        except grpc.aio.AioRpcError as error:
            raise EngineError.from_rpc(error) from error
