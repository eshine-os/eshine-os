# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
"""Unit tests for A5 preflight, rescue rejection, timeouts, and multi-session evidence."""

from __future__ import annotations

import io
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from contextlib import redirect_stdout
from unittest.mock import patch

VERIFY = Path(__file__).resolve().parents[1]
REPO = VERIFY.parents[1]
sys.path.insert(0, str(VERIFY))
sys.path.insert(0, str(REPO / "tools" / "image"))

import ci_report  # noqa: E402
from cpio_newc import pack_entry, trailer  # noqa: E402
from gatesuite import artifacts, fixtures, recipes, registry, runner  # noqa: E402
from gatesuite.gates import vm2_io  # noqa: E402
from gatesuite.model import (BLOCKED, FAIL, FLAKY, PASS, SKIP,  # noqa: E402
                             Gate, GateResult, RunReport)
from gatesuite.selection import Selection, select  # noqa: E402


def _make_cpio(entries: list[tuple[str, bytes]]) -> bytes:
    out = b""
    for ino, (name, data) in enumerate(entries, 1):
        out += pack_entry(name, data, mode=0o100644, ino=ino)
    out += trailer(mode=0o100644, ino=0)
    return out


def _make_env(tmp: Path, *, busybox: bytes | None = b"bb-v1",
              ramfs: bytes | None = None, rtos_bin: bytes | None = None) -> artifacts.Env:
    bb_path = tmp / "busybox"
    ramfs_path = tmp / "ramfs.cpio"
    rtos_path = tmp / "rtos.bin"
    elf_path = tmp / "eshine.elf"
    guest2_path = tmp / "guest2.bin"
    elf_path.write_bytes(b"elf")
    guest2_path.write_bytes(b"guest2")
    if busybox is not None:
        bb_path.write_bytes(busybox)
    elif bb_path.exists():
        bb_path.unlink()
    if ramfs is not None:
        ramfs_path.write_bytes(ramfs)
    elif ramfs_path.exists():
        ramfs_path.unlink()
    if rtos_bin is not None:
        rtos_path.write_bytes(rtos_bin)
    elif rtos_path.exists():
        rtos_path.unlink()
    run_dir = tmp / "run"
    log_dir = tmp / "logs"
    run_dir.mkdir(exist_ok=True)
    log_dir.mkdir(exist_ok=True)
    return artifacts.Env(
        repo=str(tmp),
        work=str(tmp),
        run_dir=str(run_dir),
        log_dir=str(log_dir),
        qemu="mock-qemu",
        gdb="mock-gdb",
        elf=str(elf_path),
        rtos_bin=str(rtos_path),
        guest2=str(guest2_path),
        linux_img=str(tmp / "Image"),
        initramfs=str(tmp / "initramfs.cpio"),
        busybox=str(bb_path),
        version="test",
        banner=b"eshine-os test",
        ramfs=str(ramfs_path),
    )


class A5PreflightTests(unittest.TestCase):
    def test_mixed_suite_checks_dual_ramfs(self):
        with tempfile.TemporaryDirectory() as directory:
            tmp = Path(directory)
            env = _make_env(tmp)
            dual = tmp / "build/qemu_virt/8c4g"
            dual.mkdir(parents=True)
            gate = registry.collect()["73.linux.dual_boot"]
            for bb in (b"bb-v1", b"old"):
                payload = _make_cpio([("bin/busybox", bb)])
                (dual / "ramfs.cpio").write_bytes(payload)
                (dual / "rtos.bin").write_bytes(b"hdr" + payload)
                problems = runner._missing_artifacts(gate, env)
                self.assertFalse(any("missing packed ramfs" in m for m in problems))
                self.assertEqual(any("stale ramfs" in m for m in problems), bb == b"old")

    def test_preflight_busybox_and_ramfs(self):
        with tempfile.TemporaryDirectory() as td:
            tmp = Path(td)
            # 1. Missing busybox -> Gate 06 BLOCKED (strict) / SKIP (non-strict)
            env_missing = _make_env(tmp, busybox=None,
                                    ramfs=_make_cpio([("etc/motd", b"hi")]),
                                    rtos_bin=b"hdr" + _make_cpio([("etc/motd", b"hi")]))
            probs = artifacts.artifact_problems("busybox", env_missing)
            self.assertTrue(any("missing musl busybox" in p for p in probs), probs)
            g06 = registry.collect()["06.rtos.boot"]
            for strict, expected_status in ((True, BLOCKED), (False, SKIP)):
                with redirect_stdout(io.StringIO()):
                    rep = runner.run(Selection("smoke", (g06,)), env_missing,
                                     runner.RunOptions(strict_artifacts=strict))
                self.assertEqual(rep.results[0].status, expected_status)
                self.assertEqual(rep.exit_code(), 1)

            # 2. Missing packed ramfs
            env_no_ramfs = _make_env(tmp, busybox=b"bb-v1", ramfs=None, rtos_bin=b"rtos")
            probs = artifacts.artifact_problems("busybox", env_no_ramfs)
            self.assertTrue(any("missing packed ramfs" in p for p in probs), probs)

            # 3. Ramfs packed without bin/busybox
            no_bb_cpio = _make_cpio([("etc/motd", b"hi")])
            env_lacks = _make_env(tmp, busybox=b"bb-v1", ramfs=no_bb_cpio,
                                  rtos_bin=b"pad" + no_bb_cpio + b"tail")
            probs = artifacts.artifact_problems("busybox", env_lacks)
            self.assertTrue(any("lacks bin/busybox" in p for p in probs), probs)

            # 4. Stale ramfs (different bin/busybox bytes)
            stale_cpio = _make_cpio([("bin/busybox", b"bb-old")])
            env_stale = _make_env(tmp, busybox=b"bb-new", ramfs=stale_cpio,
                                  rtos_bin=b"pad" + stale_cpio + b"tail")
            probs = artifacts.artifact_problems("busybox", env_stale)
            self.assertTrue(any("stale ramfs" in p for p in probs), probs)

            # 5. Stale rtos.bin (does not embed current ramfs.cpio)
            good_cpio = _make_cpio([("bin/busybox", b"bb-v1")])
            env_stale_bin = _make_env(tmp, busybox=b"bb-v1", ramfs=good_cpio,
                                      rtos_bin=b"old-rtos-image")
            probs = artifacts.artifact_problems("busybox", env_stale_bin)
            self.assertTrue(any("stale rtos.bin" in p for p in probs), probs)

            # 6. Fully aligned busybox + ramfs + rtos.bin -> OK
            env_ok = _make_env(tmp, busybox=b"bb-v1", ramfs=good_cpio,
                               rtos_bin=b"prefix" + good_cpio + b"suffix")
            self.assertEqual(artifacts.artifact_problems("busybox", env_ok), [])

        # Fixture artifact declarations for all VM0-attaching fixtures
        gates = registry.collect()
        for gid in ("06.rtos.boot", "07.rtos.core_tasks", "20.dual.basic",
                    "53.vm2.multi_world", "63.obs.ham_policy_tree"):
            g = gates[gid]
            tags = set(g.artifacts) | set(fixtures.fixture_artifacts(g.fixture))
            self.assertIn("busybox", tags, f"{gid} missing busybox artifact tag")

    def test_attach_vm0_rejects_rescue_immediately(self):
        class _RescueSession:
            def __init__(self):
                self.buf = bytearray()
                self.sent = []

            def mark(self):
                return len(self.buf)

            def send(self, data):
                self.sent.append(data)
                if data == "vmconsole 0\n":
                    self.buf += b"console -> vm0\r\nrescue> "

            def expect(self, needle, timeout_s, *, start=0, drain=True):
                nb = needle.encode() if isinstance(needle, str) else needle
                if self.buf.find(nb, start) < 0:
                    raise TimeoutError(f"missing {needle!r}")
                return start

            def flooded(self, start=0):
                return False

        s = _RescueSession()
        with self.assertRaisesRegex(AssertionError, "rescue>"):
            recipes.attach_vm(s, 0, "\r\nash> ", timeout_s=5.0)
        # Rejected before sending any wake newline pump.
        self.assertEqual(s.sent, ["vmconsole 0\n"])


class A5TimeoutTests(unittest.TestCase):
    def test_timeout_audit_and_timeout_report(self):
        green = select(suite="green").gates
        audit = runner.timeout_audit(green, runner.RunOptions())
        self.assertEqual(audit["gate_cap_s"], 300.0)
        self.assertEqual(audit["scenario_cap_s"], 1800.0)
        self.assertEqual(audit["capped_count"], 12)
        self.assertEqual(audit["standalone_capped_count"], 7)
        self.assertEqual(audit["batched_capped_count"], 5)
        self.assertEqual(audit["max_declared_gate"], ("41.user.part_cpu", 1080.0))
        expected_ids = {
            "31.user.ipc_mq_pipe_poll", "40.user.bsh", "41.user.part_cpu",
            "42.user.part_mem", "46.obs.coredump", "49.obs.af_unix_sock",
            "50.obs.third_party", "51.obs.cyclictest", "52.vm2.linux_boot",
            "53.vm2.multi_world", "57.host.smc_trap_deny", "70.host.virtio_rng_console",
        }
        self.assertEqual({item["gate_id"] for item in audit["capped_gates"]}, expected_ids)

        heavy_audit = runner.timeout_audit(select(suite="heavy").gates, runner.RunOptions())
        self.assertEqual(heavy_audit["capped_count"], 0)
        static_heavy = {item["gate_id"]: item for item in heavy_audit["uncapped_static_gates"]}
        self.assertIn("55.heavy.yocto_image", static_heavy)
        g55 = static_heavy["55.heavy.yocto_image"]
        self.assertEqual(g55["declared_s"], 1800.0)
        self.assertIsNone(g55["cap_s"])
        self.assertIsNone(g55["effective_s"])
        self.assertFalse(g55["enforced_by_runner"])
        self.assertEqual(g55["start_event"], "per_phase_internal")
        self.assertEqual(g55["end_event"], "no_unified_gate_cap")
        self.assertIn("1800s", g55["actual_limit"])

        with tempfile.TemporaryDirectory() as td:
            env = _make_env(Path(td))
            g = Gate("99.test.timeout", "timeout gate", "host",
                     lambda _ctx: (_ for _ in ()).throw(
                         TimeoutError("gate deadline exceeded while waiting for b'ok'")),
                     timeout_s=480.0)
            with patch.object(runner, "_missing_artifacts", return_value=[]), \
                 patch.object(runner.fixtures, "get"), \
                 patch.object(runner, "QemuSession"), \
                 redirect_stdout(io.StringIO()):
                rep = runner.run(Selection("green", (g,)), env,
                                 runner.RunOptions(retries=1, boot_retries=1))
            r = rep.results[0]
            self.assertEqual(r.status, FAIL)
            self.assertEqual(rep.exit_code(), 1)
            self.assertTrue(r.timeout["timed_out"])
            self.assertEqual(r.timeout["declared_s"], 480.0)
            self.assertEqual(r.timeout["effective_s"], 300.0)
            self.assertEqual(r.timeout["start_event"], "after_fixture_prepare")
            self.assertEqual(r.timeout["end_event"], "session_read_until")


class _MockVm2Session:
    def __init__(self, args, sock, log, name="session", *, behavior=None):
        self.args = args
        self.sock = sock
        self.log = log
        self.name = name
        self.buf = bytearray()
        self.gate_deadline = None
        self.closed_keep = []
        self._behavior = behavior or {}
        self._last_cmd = ""

    def start(self, banner, retries=1):
        pass

    def mark(self):
        return len(self.buf)

    def send(self, data):
        text = data.decode() if isinstance(data, bytes) else data
        self._last_cmd = text.strip()
        self.buf += text.encode()

    def send_guest(self, data):
        self.send(data)

    def expect(self, needle, timeout_s, *, start=0, drain=True):
        if self._behavior.get("timeout_on") == self._last_cmd:
            raise TimeoutError("gate deadline exceeded")
        reply = self._behavior.get("replies", {}).get(self._last_cmd)
        if reply is None:
            reply = self._last_cmd + "\r\n~ # "
        self.buf += reply.encode()
        return start

    def tail(self, n=4000):
        return bytes(self.buf[-n:])

    def close(self, keep=False):
        self.closed_keep.append(keep)


class A5MultiSessionTests(unittest.TestCase):
    def _run_vm2_gate(self, gate_id, fn, env, session_cls, opts):
        g = Gate(gate_id, gate_id, None, fn, timeout_s=120.0)
        with patch.object(runner, "_missing_artifacts", return_value=[]), \
             patch.object(runner, "QemuSession", session_cls), \
             patch.object(vm2_io.recipes, "qemu_args", return_value=["qemu"]), \
             patch.object(vm2_io.recipes, "boot_host"), \
             patch.object(vm2_io.recipes, "vm0_ready"), \
             patch.object(vm2_io.recipes, "vm2_ready"), \
             patch.object(vm2_io.recipes, "console_line", side_effect=lambda s, cmd: (s.send(cmd + "\n"), s.mark())[1]), \
             redirect_stdout(io.StringIO()):
            return runner.run(Selection("green", (g,)), env, opts)

    def test_multisession_pass_fail_timeout_flaky(self):
        with tempfile.TemporaryDirectory() as td:
            env = _make_env(Path(td))
            state = {"token": None, "calls": 0}

            # 1. Normal PASS for Gate 64 (two cold boots, attempts == 1)
            def factory_64_pass(args, sock, log, name="session"):
                state["calls"] += 1
                if "blk-write" in name:
                    def custom_expect(needle, timeout_s, *, start=0, drain=True):
                        cmd = s._last_cmd
                        if "echo mounted" in cmd:
                            s.buf += b"mounted\r\n~ # "
                        elif "size" in cmd:
                            s.buf += b"8192\r\n~ # "
                        elif "echo saved" in cmd:
                            tok = cmd.split()[1]
                            state["token"] = tok
                            # Write token directly at 1 MiB partition offset.
                            disk_path = [a.split("file=")[1] for a in args if "file=" in a][0]
                            raw = bytearray(6 << 20)
                            payload = tok.encode() + b"\n"
                            raw[1 << 20:(1 << 20) + len(payload)] = payload
                            Path(disk_path).write_bytes(raw)
                            s.buf += b"saved\r\n~ # "
                        return start
                else:
                    def custom_expect(needle, timeout_s, *, start=0, drain=True):
                        cmd = s._last_cmd
                        if "echo mounted" in cmd:
                            s.buf += b"mounted\r\n~ # "
                        elif "read value" in cmd:
                            s.buf += (state["token"] + "\r\n~ # ").encode()
                        return start
                s = _MockVm2Session(args, sock, log, name=name)
                s.expect = custom_expect
                return s

            rep = self._run_vm2_gate(
                "64.linux.blk_persist", vm2_io.blk_persist, env, factory_64_pass,
                runner.RunOptions(retries=1, boot_retries=1))
            r = rep.results[0]
            self.assertEqual(r.status, PASS)
            self.assertEqual(r.attempts, 1)
            self.assertEqual(len(r.sessions), 2)
            self.assertEqual([s["phase"] for s in r.sessions], ["blk-write", "blk-read"])
            self.assertEqual([s["status"] for s in r.sessions], ["OK", "OK"])
            self.assertEqual(r.log_path, r.sessions[1]["log_path"])
            self.assertEqual(r.timeout["start_event"], "after_session_prepare")
            self.assertEqual(rep.exit_code(), 0)

            # 2. Normal PASS for Gate 65 (independent NIC counters)
            def factory_65_pass(args, sock, log, name="session"):
                s = _MockVm2Session(args, sock, log, name=name)

                def custom_expect(needle, timeout_s, *, start=0, drain=True):
                    cmd = s._last_cmd
                    replies = {
                        "vmnet on": "vmnet: private link enabled\r\n",
                        "cat /sys/class/net/eth0/address": "52:55:0a:00:02:58\r\n~ # ",
                        "cat /sys/class/net/eth1/address": "52:54:00:12:34:56\r\n~ # ",
                        "ifconfig eth0 up && echo private": "private\r\n~ # ",
                        "ifconfig eth1 10.0.2.15 netmask 255.255.255.0 up && echo up": "up\r\n~ # ",
                        "ping -c 2 -W 3 10.0.2.2": "2 packets transmitted, 2 packets received, 0% packet loss\r\n~ # ",
                        "cat /sys/class/net/eth0/statistics/rx_packets": "0\r\n~ # ",
                        "cat /sys/class/net/eth0/statistics/tx_packets": "0\r\n~ # ",
                    }
                    s.buf += replies[cmd].encode()
                    return start

                s.expect = custom_expect
                return s

            rep65 = self._run_vm2_gate(
                "65.linux.ext_net_isolation", vm2_io.ext_net, env, factory_65_pass,
                runner.RunOptions(retries=1, boot_retries=1))
            r65 = rep65.results[0]
            self.assertEqual(r65.status, PASS)
            self.assertEqual(r65.attempts, 1)
            self.assertEqual(len(r65.sessions), 1)
            self.assertEqual(r65.sessions[0]["phase"], "ext-net")
            self.assertEqual(rep65.exit_code(), 0)

            # 3. Failure on second cold boot (blk-read)
            def factory_64_fail_read(args, sock, log, name="session"):
                s = _MockVm2Session(args, sock, log, name=name)

                def custom_expect(needle, timeout_s, *, start=0, drain=True):
                    cmd = s._last_cmd
                    if "blk-write" in name:
                        if "echo mounted" in cmd:
                            s.buf += b"mounted\r\n~ # "
                        elif "size" in cmd:
                            s.buf += b"8192\r\n~ # "
                        elif "echo saved" in cmd:
                            tok = cmd.split()[1]
                            disk_path = [a.split("file=")[1] for a in args if "file=" in a][0]
                            raw = bytearray(6 << 20)
                            payload = tok.encode() + b"\n"
                            raw[1 << 20:(1 << 20) + len(payload)] = payload
                            Path(disk_path).write_bytes(raw)
                            s.buf += b"saved\r\n~ # "
                    else:
                        if "echo mounted" in cmd:
                            s.buf += b"mounted\r\n~ # "
                        else:
                            s.buf += b"wrong-token\r\n~ # "
                    return start

                s.expect = custom_expect
                return s

            rep_fail = self._run_vm2_gate(
                "64.linux.blk_persist", vm2_io.blk_persist, env, factory_64_fail_read,
                runner.RunOptions(retries=1, boot_retries=1))
            rf = rep_fail.results[0]
            self.assertEqual(rf.status, FAIL)
            self.assertEqual(rf.attempts, 1)
            self.assertEqual([s["status"] for s in rf.sessions], ["OK", "FAIL"])
            self.assertEqual(rf.log_path, rf.sessions[1]["log_path"])
            self.assertIn("blk-read", rf.detail)
            self.assertEqual(rep_fail.exit_code(), 1)

            # 4. Timeout on child session
            def factory_timeout(args, sock, log, name="session"):
                s = _MockVm2Session(args, sock, log, name=name)

                def custom_expect(needle, timeout_s, *, start=0, drain=True):
                    assert s.gate_deadline is not None
                    raise TimeoutError("gate deadline exceeded")

                s.expect = custom_expect
                return s

            rep_to = self._run_vm2_gate(
                "64.linux.blk_persist", vm2_io.blk_persist, env, factory_timeout,
                runner.RunOptions(retries=1, boot_retries=1))
            rt = rep_to.results[0]
            self.assertEqual(rt.status, FAIL)
            self.assertTrue(rt.timeout["timed_out"])
            self.assertEqual(rt.sessions[-1]["status"], "TIMEOUT")
            self.assertEqual(rep_to.exit_code(), 1)

            # 5. Retry -> PASS is FLAKY and keeps first failure + log basename
            attempt_seen = {"n": 0, "first_log": ""}

            def factory_flaky(args, sock, log, name="session"):
                if "a1-" in name and not attempt_seen["first_log"]:
                    attempt_seen["first_log"] = log
                s = _MockVm2Session(args, sock, log, name=name)

                def custom_expect(needle, timeout_s, *, start=0, drain=True):
                    if "a1-" in name:
                        raise AssertionError("first-boot-boom")
                    cmd = s._last_cmd
                    if "blk-write" in name:
                        if "echo mounted" in cmd:
                            s.buf += b"mounted\r\n~ # "
                        elif "size" in cmd:
                            s.buf += b"8192\r\n~ # "
                        elif "echo saved" in cmd:
                            tok = cmd.split()[1]
                            state["token"] = tok
                            disk_path = [a.split("file=")[1] for a in args if "file=" in a][0]
                            raw = bytearray(6 << 20)
                            payload = tok.encode() + b"\n"
                            raw[1 << 20:(1 << 20) + len(payload)] = payload
                            Path(disk_path).write_bytes(raw)
                            s.buf += b"saved\r\n~ # "
                    else:
                        if "echo mounted" in cmd:
                            s.buf += b"mounted\r\n~ # "
                        elif "read value" in cmd:
                            s.buf += (state["token"] + "\r\n~ # ").encode()
                    return start

                s.expect = custom_expect
                return s

            rep_flaky = self._run_vm2_gate(
                "64.linux.blk_persist", vm2_io.blk_persist, env, factory_flaky,
                runner.RunOptions(retries=2, boot_retries=1))
            rk = rep_flaky.results[0]
            self.assertEqual(rk.status, FLAKY)
            self.assertEqual(rk.attempts, 2)
            self.assertIn("first-boot-boom", rk.detail)
            self.assertIn(Path(attempt_seen["first_log"]).name, rk.detail)
            self.assertEqual(rep_flaky.exit_code(), 1)

    def test_ci_report_accepts_enriched_summary(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            for k, ids in enumerate(ci_report.expected(), 1):
                path = root / f"green-1-{k}" / "gates-summary.json"
                path.parent.mkdir(parents=True)
                rows = [
                    GateResult(
                        g, g, "test", PASS,
                        timeout={"declared_s": 120.0, "cap_s": 300.0,
                                 "effective_s": 120.0, "capped": False,
                                 "start_event": "after_fixture_prepare",
                                 "end_event": "session_read_until",
                                 "timed_out": False},
                        sessions=[{"index": 1, "phase": "run", "status": "OK"}],
                    )
                    for g in ids
                ]
                report = RunReport(rows)
                path.write_text(json.dumps({
                    "suite": "green",
                    "partial": False,
                    "counts": report.counts(),
                    "timeouts": {"gate_cap_s": 300.0, "capped_count": 12},
                    "results": [r.as_dict() for r in report.results],
                }))
            collected = ci_report.collect(root, "1")
            self.assertEqual(collected["invalid_shards"], [])
            self.assertEqual(collected["counts"][PASS], 72)
            self.assertEqual(len(collected["gates"]), 72)


if __name__ == "__main__":
    unittest.main()
