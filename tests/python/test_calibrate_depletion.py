"""Exercise the native two-session evaluator with self-contained ITCH tapes."""

import gzip
import struct
import subprocess
from pathlib import Path

import pytest

REPO = Path(__file__).resolve().parents[2]
NSEC = 1_000_000_000
OPEN = (9 * 60 + 30) * 60 * NSEC
MIDDAY = 12 * 60 * 60 * NSEC
END = MIDDAY + 30 * 60 * NSEC


def frame(kind, ts, locate, body):
    payload = kind + struct.pack(">HH", locate, 0) + ts.to_bytes(6, "big") + body
    return struct.pack(">H", len(payload)) + payload


def session(locate, bid, ask, *, end=True):
    symbol = b"AAPL    "
    absent_locate = locate + 1
    rows = [
        frame(b"S", 0, 0, b"O"),
        frame(b"R", 1, locate, symbol + bytes(20)),
        frame(b"R", 1, absent_locate, b"MSFT    " + bytes(20)),
        frame(b"H", 2, locate, symbol + b"T " + bytes(4)),
    ]
    for ref, side, price in ((1, b"B", 100), (2, b"S", 101), (3, b"B", 99)):
        rows.append(
            frame(b"A", 3, locate, struct.pack(">QcI8sI", ref, side, 990_000, symbol, price))
        )
    rows.extend(
        (
            frame(b"S", OPEN, 0, b"Q"),
            frame(b"E", OPEN + 1, locate, struct.pack(">QIQ", 1, 100, 10)),
            frame(b"Q", OPEN + 2, locate, struct.pack(">Q8sIQc", 100, symbol, 100, 10, b"O")),
            frame(b"E", OPEN + NSEC, locate, struct.pack(">QIQ", 1, bid, 11)),
            frame(b"E", OPEN + NSEC, locate, struct.pack(">QIQ", 3, 5_000, 12)),
            frame(b"E", OPEN + NSEC, absent_locate, struct.pack(">QIQ", 1, 6_000, 13)),
            frame(b"C", OPEN + NSEC, locate, struct.pack(">QIQcI", 2, ask, 14, b"N", 105)),
            frame(b"D", OPEN + NSEC, locate, struct.pack(">Q", 2)),
            frame(b"D", MIDDAY, locate, struct.pack(">Q", 1)),
            frame(b"E", MIDDAY, locate, struct.pack(">QIQ", 3, bid + 1, 15)),
        )
    )
    if end:
        rows.append(frame(b"E", END, locate, struct.pack(">QIQ", 3, 7999, 16)))
    return b"".join(rows)


@pytest.fixture(params=["portable", "frontier"])
def calibrator(request):
    path = REPO / "build" / request.param / "mog-calibrate-depletion"
    if not path.is_file():
        pytest.skip(f"{request.param} build needs -DMOG_BUILD_EVAL=ON")
    return path


def run_calibrator(calibrator, train, test):
    return subprocess.run(
        [str(calibrator), "AAPL", str(train), str(test)],
        check=False,
        capture_output=True,
        text=True,
    )


def test_fit_and_held_out_depth(calibrator, tmp_path):
    train = tmp_path / "train.itch.gz"
    train.write_bytes(gzip.compress(session(1, 180_000, 160_000), mtime=0))
    test = tmp_path / "test.itch"
    test.write_bytes(session(2, 300, 800))
    result = run_calibrator(calibrator, train, test)
    assert result.returncode == 0, result.stderr
    assert "| Open | 180000 | 160000 | 1799.9 |" in result.stdout
    assert "| Midday | 180001 | 0 | 1800 |" in result.stdout
    assert "--depletion 0.0001000031,0.0000444457" in result.stdout
    assert "| Open | Bid | 30 | 300 |" in result.stdout
    assert "| Open | Ask | 30 | 800 |" in result.stdout
    open_rows = [line.split("|") for line in result.stdout.splitlines() if "| Open |" in line]
    assert float(open_rows[1][5]) > 5_000
    assert 0 < float(open_rows[2][5]) < 100
    assert "| Midday | Bid | 30 | 301 |" in result.stdout
    assert "| Midday | Ask | 30 | 0 | 0.0 | 0.0 | 0.0 | n/a |" in result.stdout
    assert "| 09:30 | 59.9 | 300 |" in result.stdout
    assert "| 12:00 | 60.0 | 301 |" in result.stdout
    assert run_calibrator(calibrator, train, test).stdout == result.stdout


def test_refuses_truncated_or_reused_sessions(calibrator, tmp_path):
    train = tmp_path / "train.itch"
    train.write_bytes(session(1, 90, 70))
    truncated = tmp_path / "truncated.itch"
    truncated.write_bytes(session(2, 300, 800, end=False))
    result = run_calibrator(calibrator, train, truncated)
    assert result.returncode == 1
    assert "truncated before 12:30 ET" in result.stderr
    assert not result.stdout
    result = run_calibrator(calibrator, train, train)
    assert result.returncode == 2
    assert "distinct sessions" in result.stderr
    assert not result.stdout
