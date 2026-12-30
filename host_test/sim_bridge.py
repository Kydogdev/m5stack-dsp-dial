"""Bridge between the firmware's C++ core (sim_client.exe) and sixten-tool's SimDsp.

Runs a scenario per fault profile and seed, then checks the *simulated DSP's* state
independently of what the C++ side believes. Does not modify sixten-tool; imports it.

    python sim_bridge.py                 # default profiles and seeds
    python sim_bridge.py --profile awful --seeds 1 2 3
"""

from __future__ import annotations

import argparse
import asyncio
import json
import sys
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[1] / "sixten-tool"))

from sixten.protocol import Cmd  # noqa: E402
from sixten.sim import Faults, SimDsp, SimTransport  # noqa: E402

EXE = HERE / "out" / "sim_client.exe"

PROFILES = {
    "clean": Faults(),
    "flaky": Faults(connect_fail=0.3, connect_hang=0.1, chunk_drop=0.02, reply_drop=0.05,
                    reply_late=0.03, link_drop=0.03, latency=0.03, late_delay=2.5),
    # sim.Faults.awful() with the late delay shortened so runs finish in reasonable time
    "awful": Faults(connect_fail=0.6, connect_hang=0.2, chunk_drop=0.03, reply_drop=0.05,
                    reply_late=0.03, link_drop=0.04, latency=0.03, late_delay=2.5),
}


async def run_one(profile: str, seed: int, connect_timeout_ms: int, verbose: bool) -> dict:
    dev = SimDsp(seed=seed)
    # memory 2 (slot 3) has CH9 phase-inverted and CH10 muted: they must survive sub changes
    dev.mem[3].outputs[8].phase_inverted = True
    dev.mem[3].outputs[9].mute = True
    dev.mem[3].outputs[0].gain_db = -7.0
    t = SimTransport(dev, PROFILES[profile], seed=seed)
    st: dict = {"cur": 0, "task": None, "result": None, "writer": None}

    def send(line: str) -> None:
        w = st["writer"]
        if w and not w.is_closing():
            w.write((line + "\n").encode())

    def on_data(b: bytes) -> None:
        send("N " + b.hex())

    def on_disc() -> None:
        send(f"X {st['cur']}")

    async def do_connect(session: int) -> None:
        try:
            await t.connect(on_data, on_disc)
            send(f"C {session}")
        except asyncio.CancelledError:
            raise
        except Exception as e:  # simulated HCI failure
            send(f"F {session} {e}")

    def cancel_connect() -> None:
        if st["task"] and not st["task"].done():
            st["task"].cancel()

    async def handle(reader: asyncio.StreamReader, writer: asyncio.StreamWriter) -> None:
        st["writer"] = writer
        while line := await reader.readline():
            parts = line.decode().strip().split(" ", 1)
            cmd, arg = parts[0], parts[1] if len(parts) > 1 else ""
            if cmd == "CONNECT":
                cancel_connect()
                await t.disconnect()
                st["cur"] = int(arg)
                st["task"] = asyncio.create_task(do_connect(int(arg)))
            elif cmd == "WRITE":
                try:
                    await t.write(bytes.fromhex(arg))
                except Exception:
                    pass  # the C++ side learns about drops through X / timeouts
            elif cmd == "DISCONNECT":
                cancel_connect()
                await t.disconnect()
            elif cmd == "RESULT":
                st["result"] = json.loads(arg)

    server = await asyncio.start_server(handle, "127.0.0.1", 0)
    port = server.sockets[0].getsockname()[1]
    t0 = time.monotonic()
    proc = await asyncio.create_subprocess_exec(
        str(EXE), str(port), str(connect_timeout_ms),
        stdout=asyncio.subprocess.PIPE, stderr=asyncio.subprocess.PIPE)
    try:
        out, err = await asyncio.wait_for(proc.communicate(), 900)
    except asyncio.TimeoutError:
        proc.kill()
        out, err = b"", b"timeout"
    server.close()
    elapsed = time.monotonic() - t0
    if verbose and err:
        print(err.decode(errors="replace"))

    # --- independent checks on the simulated DSP ---
    s = dev.s
    problems = []
    r = st["result"] or {}
    if proc.returncode != 0:
        problems.append(f"client exit {proc.returncode}: {err.decode(errors='replace').strip()[:300]}")
    if not r:
        problems.append("no RESULT from client")
    exp = {"master_db": -6.0, "master_mute": True, "current": 3, "ch9_db": -6.0, "ch10_db": -6.0}
    got = {"master_db": s.master.gain_db, "master_mute": s.master.mute, "current": s.presets.current,
           "ch9_db": s.outputs[8].gain_db, "ch10_db": s.outputs[9].gain_db}
    for k, v in exp.items():
        if got[k] != v:
            problems.append(f"DSP {k} = {got[k]}, expected {v}")
    if not s.outputs[8].phase_inverted or s.outputs[8].mute:
        problems.append("CH9 mute/phase not preserved")
    if not s.outputs[9].mute or s.outputs[9].phase_inverted:
        problems.append("CH10 mute/phase not preserved")
    if s.outputs[0].gain_db != -7.0:
        problems.append("CH1 was touched")
    sets = [c for c, _ in dev.applied if c == Cmd.MASTERVOL_SET]
    loads = [p for c, p in dev.applied if c == Cmd.PRESET_LOAD]
    if any(p != bytes([3]) for p in loads):
        problems.append(f"unexpected PRESET_LOAD payloads {loads}")
    return {"profile": profile, "seed": seed, "ok": not problems, "problems": problems,
            "seconds": round(elapsed, 1), "master_sets_applied": len(sets), "client": r}


async def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--profile", choices=list(PROFILES), action="append")
    ap.add_argument("--seeds", type=int, nargs="+", default=[1, 2, 3])
    ap.add_argument("--connect-timeout-ms", type=int, default=3000,
                    help="the firmware uses 15000; shortened because simulated hangs are common")
    ap.add_argument("-v", "--verbose", action="store_true")
    a = ap.parse_args()
    profiles = a.profile or ["clean", "flaky", "awful"]
    if not EXE.exists():
        print(f"{EXE} missing; run build.bat first")
        return 2
    runs = [run_one(p, s, a.connect_timeout_ms, a.verbose) for p in profiles for s in a.seeds]
    results = await asyncio.gather(*runs)
    bad = 0
    for res in results:
        c = res["client"]
        line = (f"{res['profile']:6} seed {res['seed']}: {'PASS' if res['ok'] else 'FAIL'} "
                f"{res['seconds']:5}s  master sets applied={res['master_sets_applied']} "
                f"connects={c.get('connects')}/{c.get('connect_attempts')} drops={c.get('drops')} "
                f"timeouts={c.get('timeouts')} resends={c.get('resends')} "
                f"unsolicited={c.get('unsolicited')} user_retries={c.get('user_retries')}")
        print(line)
        for p in res["problems"]:
            print("    -", p)
        bad += not res["ok"]
    print(f"\n{len(results) - bad}/{len(results)} scenario runs passed")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(asyncio.run(main()))
