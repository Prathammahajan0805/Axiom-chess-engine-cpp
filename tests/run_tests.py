#!/usr/bin/env python3
"""Release smoke tests: perft counts and bad-input handling. Usage: run_tests.py ./chess"""
import subprocess
import sys
import threading

ENGINE = sys.argv[1] if len(sys.argv) > 1 else "./chess"

PERFT = [
    ("rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1", 5, 4865609),
    ("r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1", 4, 4085603),
    ("8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - - 0 1", 5, 674624),
    ("r3k2r/Pppp1ppp/1b3nbN/nP6/BBP1P3/q4N2/Pp1P2PP/R2Q1RK1 w kq - 0 1", 4, 422333),
    ("rnbq1k1r/pp1Pbppp/2p5/8/2B5/8/PPP1NnPP/RNBQK2R w KQ - 1 8", 4, 2103487),
    ("r4rk1/1pp1qppp/p1np1n2/2b1p1B1/2B1P1b1/P1NP1N2/1PP1QPPP/R4RK1 w - - 0 10", 4, 3894594),
]

BAD_INPUT = [
    "setoption name Hash value abc",
    "setoption name Threads value 99999999999999999999",
    "setoption name Move Overhead value abc",
    "setoption name Move Overhead value 99999999999999999999",
    "setoption name Move Overhead value -50",
    "setoption name Move Overhead",
    "go depth x",
    "go perft 0",
    "go perft -3",
    "bench x",
    "bench 0",
    "position fen garbage",
    "position fen",
    "position fen 8/8/8/8/8/8/8/8 w - - 0 1",
    "position fen 4k3/8/8/8/8/8/8/9K w - - 0 1",
    "position fen 4k3/8/8/8/8/8/8/P3K3 w - - 0 1",
    "position fen 4k3/4R3/8/8/8/8/8/4K3 w - - 0 1",
    "position fen 4k3/8/8/8/8/8/8/4K3 w KQkq - 0 1",
    "position fen 4k3/8/8/8/8/8/8/4K3 w - z9 0 1",
    "position fen 4k3/8/8/8/8/8/8/4K3 w - e6 0 1",
    "position startpos moves " + "g1f3 g8f6 f3g1 f6g8 " * 200,
]


def run(commands):
    return subprocess.run([ENGINE], input=commands, capture_output=True, text=True, timeout=300)


failed = 0
for fen, depth, expected in PERFT:
    out = run(f"position fen {fen}\ngo perft {depth}\nquit\n").stdout
    got = int(out.split("Nodes:")[-1].split()[0])
    failed += got != expected
    print("ok  " if got == expected else "FAIL", f"perft {depth}: {got}  {fen}")

for command in BAD_INPUT:
    # the engine must survive the command and still search; 'stop' ends the search
    result = run(f"{command}\nisready\ngo depth 4\nisready\nstop\nquit\n")
    ok = result.returncode == 0 and "readyok" in result.stdout and "bestmove" in result.stdout
    failed += not ok
    print("ok  " if ok else "FAIL", command[:70])

for command in ("go depth 200", "go wtime -5 btime -5"):
    p = subprocess.Popen([ENGINE], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
    p.stdin.write(f"position fen 8/8/8/4k3/8/8/8/4K3 w - - 0 1\n{command}\n")
    p.stdin.flush()
    ok = False
    try:
        timer = threading.Timer(30, p.kill)
        timer.start()
        for line in p.stdout:
            if line.startswith("bestmove"):
                ok = True
                break
        timer.cancel()
        p.stdin.write("quit\n")
        p.stdin.flush()
        ok = ok and p.wait(10) == 0
    except Exception:
        p.kill()
        ok = False
    failed += not ok
    print("ok  " if ok else "FAIL", command)

print("all passed" if not failed else f"{failed} failed")
