#!/usr/bin/env python3
# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT
"""Checks the locking of the acknowledgments in the bundled Paho MQTTv5 client (qore#9471, qore#9551).

An acknowledgment that the callback of the Paho client queues while the client is disconnected stops the next connect
(see third-party/paho-mqttv5-client/README.md, problem 4).  The patched client queues an acknowledgment only while it
is connected: ClientState.sendAckIfConnected() checks the connected flag and queues the acknowledgment with the queue
lock held, and ClientState.disconnected() clears the flag with the same lock held before it clears the pending flows.
Both the automatic QoS 1 PUBACK (CommsCallback.handleMessage()) and a manual acknowledgment
(CommsCallback.messageArrivedComplete()) use it, with the acknowledgment lock held, after the check of the callback
thread's generation.

The tests of test/MqttDataProvider.qtest show the behavior, but a flag cleared without the queue lock is a race that
no deterministic test can make: it shows only when disconnected() runs between the check and the queueing of an
acknowledgment that another thread makes, and a test cannot wait for disconnected() to be blocked on the queue lock
without polling or a timeout.  This test therefore checks the compiled classes of the bundled jar instead: their
bytecode (as printed by javap) must make the accesses above in a block synchronized on the lock.  An instruction is
in such a block when an exception table entry of any type covers it whose handler releases the monitor of the local
variable that holds the lock (as both ECJ and javac compile a synchronized block).

usage: test-paho-ack-locking.py --jar <patched Paho jar> (--javap <javap> | --javac <javac>)
"""
import argparse
import os
import re
import shutil
import subprocess
import sys
import unittest

INTERNAL = "org.eclipse.paho.mqttv5.client.internal"

ARGS = None
CLASSES = {}

INSN = re.compile(r"^\s+(\d+): (\w+)\s*(.*)$")
HANDLER = re.compile(r"^\s+(\d+)\s+(\d+)\s+(\d+)\s+(\S+)\s*$")
LOCAL = re.compile(r"^[ai]?(?:store|load)_?(\d+)$")


class Method:
    """the instructions and the exception table of a method from javap -c output"""

    def __init__(self, signature):
        self.signature = signature
        # (offset, opcode, operands)
        self.insns = []
        # (from, to, target, type)
        self.handlers = []

    def index(self, offset):
        """returns the index of the instruction at the given offset"""
        for i, (off, _, _) in enumerate(self.insns):
            if off == offset:
                return i
        raise AssertionError(f"{self.signature}: no instruction at offset {offset}")

    def local_of(self, i):
        """returns the local variable index of a load or store instruction, or None"""
        op, operands = self.insns[i][1], self.insns[i][2]
        m = LOCAL.match(op)
        if m:
            return int(m.group(1))
        if op in ("astore", "aload"):
            return int(operands.split()[0])
        return None

    def lock_locals(self, field):
        """returns the local variables that hold the given lock field for a monitorenter"""
        rv = set()
        for i, (_, op, _) in enumerate(self.insns):
            if op != "monitorenter":
                continue
            # aload_0; getfield <field>; dup; astore N; monitorenter
            if (i >= 3 and self.insns[i - 3][1] == "getfield" and f"Field {field}:" in self.insns[i - 3][2]
                    and self.insns[i - 2][1] == "dup" and self.insns[i - 1][1].startswith("astore")):
                rv.add(self.local_of(i - 1))
        return rv

    def releases(self, target):
        """returns the local variable whose monitor the handler at the given offset releases first, or None"""
        i = self.index(target)
        # ECJ: aload N; monitorexit; javac: astore E; aload N; monitorexit
        for j in range(i, min(i + 3, len(self.insns) - 1)):
            if self.insns[j][1].startswith("aload") and self.insns[j + 1][1] == "monitorexit":
                return self.local_of(j)
        return None

    def locked(self, offset, field):
        """returns True if the instruction at the given offset runs with the monitor of the given lock field held"""
        lock_locals = self.lock_locals(field)
        for start, end, target, kind in self.handlers:
            if kind == "any" and start <= offset < end and self.releases(target) in lock_locals:
                return True
        return False

    def find(self, opcode, text):
        """returns the offsets of the instructions with the given opcode whose operands contain the given text"""
        return [off for off, op, operands in self.insns if op == opcode and text in operands]

    def calls(self, text):
        """returns the offsets of the method invocations whose operands contain the given text"""
        return [off for off, op, operands in self.insns if op.startswith("invoke") and text in operands]


def parse(output):
    """returns the methods of javap -c -p output by their declarations"""
    methods = {}
    cur = None
    in_handlers = False
    for line in output.splitlines():
        if line.startswith("  ") and not line.startswith("   ") and line.rstrip().endswith(";"):
            cur = Method(line.strip())
            methods[cur.signature] = cur
            in_handlers = False
            continue
        if cur is None:
            continue
        if line.strip() == "Exception table:":
            in_handlers = True
            continue
        if in_handlers:
            m = HANDLER.match(line)
            if m:
                cur.handlers.append((int(m.group(1)), int(m.group(2)), int(m.group(3)), m.group(4)))
                continue
            if not line.strip().startswith("from"):
                in_handlers = False
        m = INSN.match(line)
        if m:
            cur.insns.append((int(m.group(1)), m.group(2), m.group(3)))
    return methods


def find_javap():
    """returns the javap of the JDK of the given javac, or the given javap"""
    if ARGS.javap:
        return ARGS.javap
    for javac in (os.path.realpath(ARGS.javac), ARGS.javac):
        javap = os.path.join(os.path.dirname(javac), "javap")
        if os.access(javap, os.X_OK):
            return javap
    javap = shutil.which("javap")
    if javap:
        return javap
    raise AssertionError(f"no javap found next to {ARGS.javac}")


def method(cls, name):
    """returns the method of the given class and name (one method of that name must exist)"""
    if cls not in CLASSES:
        out = subprocess.run([find_javap(), "-c", "-p", "-cp", ARGS.jar, f"{INTERNAL}.{cls}"], check=True,
                             capture_output=True, text=True).stdout
        CLASSES[cls] = parse(out)
    found = [m for sig, m in CLASSES[cls].items() if re.search(rf"\b{re.escape(name)}\(", sig)]
    if len(found) != 1:
        raise AssertionError(f"{cls}: {len(found)} methods named {name}")
    return found[0]


class TestPahoAckLocking(unittest.TestCase):
    def test_parser(self):
        """the parser finds the synchronized block of a method that has one"""
        m = method("ClientState", "sendAckIfConnected")
        self.assertTrue(m.insns, "the method has instructions")
        self.assertEqual(1, len(m.lock_locals("queueLock")), "one monitor of the queue lock")
        # the return of the method follows its synchronized block
        self.assertFalse(m.locked(m.insns[-1][0], "queueLock"), "the method's last instruction is not locked")

    def test_disconnected_clears_flag_with_queue_lock(self):
        """disconnected() clears the connected flag with the queue lock held (the jFlagNoLock mutant fails)"""
        m = method("ClientState", "disconnected")
        writes = m.find("putfield", "Field connected:Z")
        self.assertTrue(writes, "disconnected() clears the connected flag")
        for off in writes:
            i = m.index(off)
            self.assertEqual("iconst_0", m.insns[i - 1][1], f"the write at {off} clears the flag")
            self.assertTrue(m.locked(off, "queueLock"), f"the write at {off} is made with the queue lock held")
        # and before it clears the pending flows
        clears = [off for off in m.find("getfield", "Field pendingFlows:") if m.insns[m.index(off) + 1][1]
                  .startswith("invoke") and "clear" in m.insns[m.index(off) + 1][2]]
        self.assertTrue(clears, "disconnected() clears the pending flows")
        self.assertLess(max(writes), min(clears), "the flag is cleared before the pending flows")

    def test_send_ack_if_connected_checks_flag_with_queue_lock(self):
        """sendAckIfConnected() checks the connected flag and queues the acknowledgment with the queue lock held"""
        m = method("ClientState", "sendAckIfConnected")
        reads = m.find("getfield", "Field connected:Z")
        self.assertTrue(reads, "sendAckIfConnected() checks the connected flag")
        sends = m.calls("Method send:")
        self.assertTrue(sends, "sendAckIfConnected() queues the acknowledgment")
        for off in reads + sends:
            self.assertTrue(m.locked(off, "queueLock"), f"the instruction at {off} runs with the queue lock held")
        self.assertLess(min(reads), min(sends), "the flag is checked before the acknowledgment is queued")

    def check_ack(self, name):
        """checks that the given CommsCallback method queues its acknowledgment only through
        ClientState.sendAckIfConnected(), after the generation check, with the acknowledgment lock held"""
        m = method("CommsCallback", name)
        self.assertEqual([], m.calls("internalSend"), f"{name}() does not queue an acknowledgment directly")
        acks = m.calls("sendAckIfConnected:")
        self.assertTrue(acks, f"{name}() acknowledges through sendAckIfConnected()")
        checks = m.calls("Method isCurrent:")
        self.assertTrue(checks, f"{name}() checks the callback thread's generation")
        for off in acks + checks:
            self.assertTrue(m.locked(off, "ackLock"), f"{name}(): the instruction at {off} runs with the "
                            "acknowledgment lock held")
        self.assertLess(min(checks), min(acks), f"{name}(): the generation is checked before the acknowledgment")

    def test_automatic_puback(self):
        """the automatic QoS 1 PUBACK is queued only while connected and on its own connection (qore#9551)"""
        self.check_ack("handleMessage")

    def test_manual_ack(self):
        """a manual acknowledgment is queued only while connected and on its own connection (qore#9471)"""
        self.check_ack("messageArrivedComplete")

    def test_ack_helper(self):
        """the callback's helper queues an acknowledgment through ClientState.sendAckIfConnected()"""
        m = method("CommsCallback", "sendAckIfConnected")
        self.assertTrue(m.calls("ClientState.sendAckIfConnected:"), "it calls ClientState.sendAckIfConnected()")
        self.assertEqual([], m.calls("internalSend"), "it does not queue an acknowledgment directly")


def main():
    global ARGS
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--jar", required=True)
    g = ap.add_mutually_exclusive_group(required=True)
    g.add_argument("--javap")
    g.add_argument("--javac")
    ARGS, rest = ap.parse_known_args()
    unittest.main(argv=[sys.argv[0]] + rest, verbosity=2)


if __name__ == "__main__":
    main()
