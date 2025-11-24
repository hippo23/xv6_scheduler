#!/bin/bash

N=${N:-3}

#POLICIES=("RR" "MQSS")
#PROGRAMS=("test_cpu" "test_io" "test_fork_cpu" "test_fork_io" "test_bg")

LOGDIR="runner_logs"

POLICIES=("RR" "MQSS")
PROGRAMS=("test_bg")

mkdir -p $LOGDIR

for policy in "${POLICIES[@]}"; do
    echo "Building policy: $policy"

    # rebuild xv6 with the selected policy
    make clean > /dev/null      # this is where you throw away output apparently
    #make SCHEDULING_POLICY=$policy > /dev/null

    # throwaway run
    #echo "Priming with throwaway run..."
    #(echo "shutdown"; sleep 1) | CPUS=1 make SCHEDULING_POLICY=$policy qemu > /dev/null
    #CPUS=1 make SCHEDULING_POLICY=$policy qemu > /dev/null
    #echo "AAA"

    #export QEMUOPTS="-nographic"

    for prog in "${PROGRAMS[@]}"; do
        echo "Running program: $prog under $policy"

        for ((k=1; k<=N; k++)); do
            echo "Running make clean"
            make clean > /dev/null

            logfile="$LOGDIR/${policy}-${prog}-${k}.txt"
            echo "Generating $logfile"
            
            #PROG="$prog" \
            #SCHEDULING_POLICY="$policy" \
            #./run_xv6_expect.exp > "$logfile" 2>&1

            CPUS=1 make SCHEDULING_POLICY=$policy qemu > "$logfile"

            #printf "%s\n" "$prog" "shutdown" | CPUS=1 make SCHEDULING_POLICY=$policy qemu > "$logfile" 2>&1

#            CPUS=1 make SCHEDULING_POLICY=$policy qemu <<EOF > "$logfile"
#$prog
#shutdown
#EOF

        done
    done
done