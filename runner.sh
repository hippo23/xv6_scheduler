#!/bin/bash

N=${N:-20}

POLICIES=("RR" "MQSS")
PROGRAMS=("test_cpu" "test_io" "test_fork_cpu" "test_fork_io" "test_bg")

LOGDIR="runner_logs"

#POLICIES=("RR" "MQSS")
#PROGRAMS=("test_fork_io")

mkdir -p $LOGDIR

for policy in "${POLICIES[@]}"; do
    echo "Building policy: $policy"

    # rebuild xv6 with the selected policy
    #make clean > /dev/null      # this is where you throw away output apparently

    for prog in "${PROGRAMS[@]}"; do
        echo "Switching git branches"
        phase_prog="phase5_${prog}"
        git switch $phase_prog

        echo "Running program: $prog under $policy"

        for ((k=1; k<=N; k++)); do
            echo "Running make clean"
            make clean > /dev/null

            logfile="$LOGDIR/${policy}-${prog}-${k}.txt"
            echo "Generating $logfile"

            CPUS=1 make SCHEDULING_POLICY=$policy qemu > "$logfile"


        done
    done
done