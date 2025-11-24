#!/usr/bin/env python3
import re
import sys

LOG_DIR = "sanity_check_logs"
LOG_FILE = f"{LOG_DIR}/MQSS_test_fork.log"
DEFAULT_QUANTUM = 10

# prefix before processes
#<tick>|<set>|<level>(<quantum left>)
prefix_re = re.compile(
    r"^(?P<tick>\d+)\|(?P<set>active|expired)\|(?P<level>\d+)\((?P<qleft>-?\d+)\),"
)

# process blocks
# [<PID>]<processname>:<state number>(<quantum left>)
proc_re = re.compile(
    r"\[(?P<pid>\d+)\](?P<name>[^:]+):(?P<state>\d+)\((?P<pqleft>-?\d+)\),?"
)

prev = {}            # (pid,name) → (set, level, qleft)
errors = []          # incorrect behavior
replenishments = []  # correct behavior
expired_moves = []   # tracking expired set moves
test_fork_pids = set()

def check_replenishment(key, tick, name, pid, prev_data, cur_data):
    prev_set, prev_level, prev_q = prev_data
    line_set, line_level, pqleft = cur_data
    
    # check if process quantum consumed is also consumed in level quantum
    delta_proc = prev_q - pqleft
    
    # check if it should replenish (level drop or set switch)
    eligible = (line_level > prev_level) or (line_set != prev_set)
    
    # replenished when it should not
    if (not eligible) and (pqleft > prev_q):
        errors.append(
            f"[ERROR] Tick {tick}: {name} (PID {pid}) replenished without level drop or set switch"
            f"({prev_q} → {pqleft}, level {prev_level}→{line_level}, set {prev_set}→{line_set})"
        )
        return
    
    # should replenish but did not
    if eligible: 
        if pqleft == DEFAULT_QUANTUM:
            ...
        elif pqleft <= prev_q:
            errors.append(
                f"[ERROR] Tick {tick}: {name} (PID {pid}) should have replenished but did not "
                f"({prev_q} → {pqleft}, level {prev_level}→{line_level}, set {prev_set}→{line_set})"
            )
            return
    
    # replenishes correctly
    if eligible and (pqleft >= prev_q):
        reason = "level drop" if line_level > prev_level else "set switch"
        replenishments.append(
            f"Tick {tick}: {name} (PID {pid}) replenished due to {reason} ({prev_q} → {pqleft})"
        )

    # if delta_proc < -2:
    #     errors.append(
    #         f"[ERROR] Tick {tick}: {name} (PID {pid}) quantum consumed inconsistent with level "
    #     )

    if prev_q == 0:
        expected_level = prev_level + 1 if prev_level < 5 else 5
        if line_level != expected_level:
            errors.append(
                f"[ERROR] Tick {tick}: {name} (PID {pid}) should have leveled down at pqleft=1 "
                f"(level {prev_level} → {line_level}, expected {expected_level})"
            )
        
    elif line_level != prev_level:
        errors.append(
            f"[ERROR] Tick {tick}: {name} (PID {pid}) changed level unexpectedly "
            f"(level {prev_level} → {line_level}) with pqleft={prev_q}"
        )

def check_expired_move(key, tick, name, pid, prev_data, cur_data):
    prev_set, prev_level, prev_q = prev_data
    line_set, line_level, pqleft = cur_data
    
    # check if process moved from active to expired
    if prev_set == "active" and line_set == "expired":
        if prev_level != 5:
            errors.append(
                f"[ERROR] Tick {tick}: {name} (PID {pid}) moved to expired set from level {prev_level} (not lowest)"
            )
        elif line_level == prev_level:
            expired_moves.append(
                f"Tick {tick}: {name} (PID {pid}) moved to expired at same level {line_level} "
            )
        else:
            errors.append(
                f"[ERROR] Tick {tick}: {name} (PID {pid}) moved to expired set at different level {line_level} (from level {prev_level})"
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
        
        if name == "test_fork":
            test_fork_pids.add(pid)
        
        if key in prev:
            prev_data = prev[key]
            check_replenishment(key, tick, name, pid, prev_data, cur_data)
            check_expired_move(key, tick, name, pid, prev_data, cur_data)
        
        prev[key] = cur_data

# process the log file
with open(LOG_FILE) as f:
    for raw in f:
        if raw.strip() == "$ shutdown":
            
            break
        process_line(raw.strip())
        
if len(test_fork_pids) != 6:
    errors.append(f"[ERROR] Expected 6 test_fork processes, found {len(test_fork_pids)}: {sorted(test_fork_pids)}")

# print("\nQuantum Replenishment:")
# if replenishments:
#     for r in replenishments:
#         print("  " + r)
# else:
#     print("  None")

# print("\nExpired Set Moves:")
# if expired_moves:
#     for m in expired_moves:
#         print("  " + m)
# else:
#     print("  None")

print("ERRORS DETECTED:")
if errors:
    for e in errors:
        print("  " + e)
    print("[FAIL]: Errors detected!")
    sys.exit(1)
else:
    print("  None\n[PASS]: All checks successful!")