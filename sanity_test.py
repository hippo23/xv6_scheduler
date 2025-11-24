#!/usr/bin/env python3
import re
import sys

LOG_DIR = "sanity_check_logs"
LOG_FILE = f"{LOG_DIR}/MQSS_test_fork.log"
DEFAULT_QUANTUM = 10

# prefix before processes
#<tick>|<set>|<level>(<quantum left>)
prefix_re = re.compile(
    r"^(?P<tick>\d+)\|(?P<set>active|expired)\|(?P<level>\d+)\((?P<qleft>\d+)\),"
)

# process blocks
# [<PID>]<processname>:<state number>(<quantum left>)
proc_re = re.compile(
    r"\[(?P<pid>\d+)\](?P<name>[^:]+):(?P<state>\d+)\((?P<pqleft>\d+)\),"
)

prev = {}            # (pid,name) → (set, level, qleft)
errors = []          # incorrect behavior
replenishments = []  # correct behavior

# track sets
active_set = []
expired_set = []
prev_active_set = []
prev_expired_set = []
prev_runnable_active = False

def detect_set_swap(tick, current_processes):
    global active_set, expired_set
    
    runnable_active = [(pid, name) for (pid, name) in active_set for (c_pid, c_name, state) in current_processes if (pid, name) == (c_pid, c_name) and state in (3, 4)]
    if not runnable_active:
        

def check_replenishment(key, tick, name, pid, prev_data, cur_data):
    prev_set, prev_level, prev_q = prev_data
    line_set, line_level, pqleft = cur_data

    # check if it should replenish (level drop or set switch)
    eligible = (line_level > prev_level) or (line_set != prev_set)

    # replenished when it should not
    if (not eligible) and (pqleft > prev_q):
        errors.append(
            f"[ERROR] Tick {tick}: {name} (PID {pid}) replenished WITHOUT level drop or set switch! "
            f"({prev_q} → {pqleft}, level {prev_level}→{line_level}, set {prev_set}→{line_set})"
        )
        return

    # should replenish but did not
    if eligible: 
        if  pqleft == DEFAULT_QUANTUM:
            ...
        elif pqleft <= prev_q:
            errors.append(
                f"[ERROR] Tick {tick}: {name} (PID {pid}) SHOULD have replenished but did NOT! "
                f"({prev_q} → {pqleft}, level {prev_level}→{line_level}, set {prev_set}→{line_set})"
            )
            return

    # replenishes correctly
    if eligible and (pqleft >= prev_q):
        reason = "level drop" if line_level > prev_level else "set switch"
        replenishments.append(
            f"Tick {tick}: {name} (PID {pid}) replenished due to {reason} ({prev_q} → {pqleft})"
        )

def process_line(line):
    pref = prefix_re.match(line)
    if not pref:
        return

    tick = int(pref.group("tick"))
    line_set = pref.group("set")
    line_level = int(pref.group("level"))

    for m in proc_re.finditer(line):
        pid = int(m.group("pid"))
        name = m.group("name")
        pqleft = int(m.group("pqleft"))

        key = (pid, name)
        cur_data = (line_set, line_level, pqleft)

        if key in prev:
            prev_data = prev[key]
            check_replenishment(
                key, tick, name, pid, prev_data, cur_data
            )

        prev[key] = cur_data

with open(LOG_FILE) as f:
    for raw in f:
        process_line(raw.strip())

print("\nQuantum Replenishments:")
if replenishments:
    for r in replenishments:
        print("  " + r)
else:
    print("  None\n")

print("Replenishment Errors:")
if errors:
    for e in errors:
        print("  " + e)
    sys.exit(1)
else:
    print("  None: Passed!")
