"""What of this machine and this user must not reach a text that is pasted or shared (L1-T6, L1-T7): a home
folder, this computer's name and the user's login name.

`scrub` rewrites a text we wrote or quote (`doctor`'s lines, the report's own files). `find` only counts: it
is for a file that is the user's own (their board, their project), which perfboard must never change, so the
user is told instead (`reporting.py`).
"""

from __future__ import annotations

import getpass
import re
import socket
from pathlib import Path

# Any user's home folder in a text: Linux, macOS, Windows under WSL (`/mnt/c/Users/name`) and Windows itself
# (`C:\Users\name`, with one backslash or two).
_HOME_FOLDERS = re.compile(
    r"/mnt/[a-zA-Z]/Users/[^/\s|]+|/(?:home|Users)/[^/\s|]+|/root(?=/|\s|$)"
    r"|[A-Za-z]:\\{1,2}Users\\{1,2}[^\\/\s|\"']+"
)
# The same, in a file's bytes: also a Windows home folder, with one backslash or two (KiCad writes a string's
# backslash twice).
_HOME_FOLDERS_IN_FILES = re.compile(
    rb"/(?:home|Users)/[^/\s|\"')]+|/root(?=/|\s|\"|$)|[A-Za-z]:\\{1,2}Users\\{1,2}[^\\/\s\"')]+"
)
# A login name shorter than this is not looked for in files: it would match ordinary words.
_MIN_NAME_IN_FILES = 3


def home_folder() -> str:
    """This user's home folder as text, or "" if none or `/` (replacing `/` would break every path)."""
    try:
        home = str(Path.home())
    except RuntimeError:
        return ""
    return home if len(home) > 1 and home.rstrip("/") else ""


def host_name() -> str:
    return socket.gethostname()


def user_name() -> str:
    """The login name of this user, or "" if the system does not know it."""
    try:
        return getpass.getuser()
    except (KeyError, OSError):
        return ""


def scrub(text: str) -> str:
    """`text` with this user's home folder as `~`, any home folder (a Windows one too) as `<home>`, this
    computer's name as `<host>` and this user's login name as `<user>`. A name is replaced only as a whole
    word."""
    home = home_folder()
    if home:
        text = text.replace(home, "~")
    text = _HOME_FOLDERS.sub("<home>", text)
    for name, word in ((host_name(), "<host>"), (user_name(), "<user>")):
        if name:
            text = re.sub(rf"(?<![\w.-]){re.escape(name)}(?![\w.-])", word, text)
    return text


def find(data: bytes) -> dict[str, int]:
    """How often `data` (a file) names a home folder, this computer or this user, by what it names; kinds with
    no hit are left out. A home folder is any user's: it names a person too, and in a board file it is most
    often a path to a 3D model. The names themselves are never in the answer."""
    homes = len(_HOME_FOLDERS_IN_FILES.findall(data))
    own_home = home_folder().encode()
    if own_home and not _HOME_FOLDERS_IN_FILES.fullmatch(own_home):  # a home folder the patterns don't know
        homes += data.count(own_home)
    found = {
        "a home folder": homes,
        "this computer's name": _count_word(data, host_name()),
        "your login name": _count_word(data, user_name(), skip_short=True),
    }
    return {kind: count for kind, count in found.items() if count}


def _count_word(data: bytes, name: str, skip_short: bool = False) -> int:
    """How often `name` stands in `data` as a whole word."""
    if not name or (skip_short and (len(name) < _MIN_NAME_IN_FILES or name == "root")):
        return 0
    pattern = rb"(?<![\w.-])" + re.escape(name.encode()) + rb"(?![\w.-])"
    return len(re.findall(pattern, data))
