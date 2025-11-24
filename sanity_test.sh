#!/bin/bash
set -e
LOG_DIR="sanity_check_logs"
POLICIES=("RR" "MQSS")
TESTS=("test_fork")
mkdir -p "$LOG_DIR"

for policy in "${POLICIES[@]}"; do
    echo "Building xv6 with scheduler: $policy" 
    make clean > /dev/null 2>&1
    make SCHEDULING_POLICY="$policy" CPUS=1 > /dev/null 2>&1
    for test_prog in "${TESTS[@]}"; do
        LOG_FILE="$LOG_DIR/${policy}_${test_prog}.log"
        echo "[RUN] $test_prog under $policy -> $LOG_FILE"
        expect > "$LOG_FILE" 2>&1 <<EOF
spawn env CPUS=1 make qemu
set timeout 60
expect "init: starting sh"
expect "\$ "
sleep 0.5
send "${test_prog}\r"
expect "\$ "
sleep 0.3
send "shutdown\r"
expect eof
EOF
        # check if using correct scheduler
        if grep -q "Using Policy: $policy" "$LOG_FILE"; then
            echo "[PASS] correct scheduler detected ($policy)"
        else
            echo "[FAIL] scheduler mismatch! Expected $policy"
        fi

        if [ "$policy" = "RR" ]; then
            total=$(grep -cE "^[0-9]+\|active\|" "$LOG_FILE" || echo 0)
            valid=$(grep -cE "^[0-9]+\|active\|[0-9]+\([0-9]+\),\[[0-9]+\][^:]+:[0-9]+\([-?0-9]+\)" "$LOG_FILE" || echo 0)
            if [ "$total" -eq "$valid" ] && [ "$total" -gt 0 ]; then
                echo "[PASS] All RR scheduler output lines match format"
            else
                echo "[FAIL] RR format mismatch"
            fi
        elif [ "$policy" = "MQSS" ]; then
            total=$(grep -cE "^[0-9]+\|(active|expired)\|[0-9]+\([0-9]+\)," "$LOG_FILE" || echo 0)
            # format: tick|set|level(quantum),[PID]name:state(quantum), 
            valid=$(grep -cE "^[0-9]+\|(active|expired)\|[0-9]+\(-?[0-9]+\),\[[0-9]+\][^:]+:[0-9]+\(-?[0-9]+\)" "$LOG_FILE" || echo 0)
            if [ "$total" -eq "$valid" ] && [ "$total" -gt 0 ]; then
                echo "[PASS] All MQSS scheduler output lines match format"
            else
                echo "[FAIL] MQSS format mismatch"
            fi
        fi
    done
done
python3 sanity_test.py
echo "Sanity check completed."