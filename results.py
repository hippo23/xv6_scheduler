from __future__ import annotations
from dataclasses import dataclass
from enum import IntEnum
import re
import os
from typing import Sequence, List

import matplotlib.pyplot as plt
import pandas as pd
import scipy
import scipy.stats as stats
import seaborn as sns
import numpy as np

# CONFIG

LOG_DIR = "runner_logs"         # folder where runner.sh writes to
N_DEFAULT = 20                  
METRICS = (
    "context_switches",
    "response_time",
    "total_running_time",
    "turnaround_time",
    "percentage_of_cpu_time",
)

class State(IntEnum):
    UNUSED = 0
    USED = 1
    SLEEPING = 2
    RUNNABLE = 3
    RUNNING = 4
    ZOMBIE = 5


@dataclass(frozen=True)
class ProcessSnapshot:
    pid: int
    name: str
    state: State
    quantum_left: int | None = None


@dataclass(frozen=True)
class TickState:
    tick: int
    processes: Sequence[ProcessSnapshot]

    @classmethod
    def from_schedlog_line(cls, line: str) -> TickState:
        """
        Assumes the following format
        <tick>|<set>|<level>(<quantum left>),[<PID>]<process name>:<state>(<quantum left>),...
        It will return a TickState with all processes found on that line.
        """
        line = line.strip()
        if not line:
            raise RuntimeError("Empty schedlog line encountered")

        # first token is tick number
        parts = line.split("|", 2)
        
        if len(parts) < 2:
            raise RuntimeError(f"Can't parse schedlog line: {line}")

        tick = int(parts[0])

        # use regex to capture the pattenrn [PID]name:state(quantum))
        proc_re = re.compile(r"\[(?P<pid>\d+)\]\*?(?P<name>[^:,\s]+):(?P<state>\d+)\((?P<quant>\d+)\)")
        snapshots: list[ProcessSnapshot] = []
        for m in proc_re.finditer(line):
            pid = int(m.group("pid"))
            name = m.group("name")
            state = State(int(m.group("state")))
            quant = int(m.group("quant"))
            snapshots.append(ProcessSnapshot(pid=pid, name=name, state=state, quantum_left=quant))

        return TickState(tick=tick, processes=snapshots)

    def is_pid_present(self, pid: int) -> bool:
        return any(p.pid == pid for p in self.processes)


@dataclass(frozen=True)
class ProcessMetrics:
    pid: int
    program: str
    policy: str
    run: int
    first_execution_tick: int
    arrival_tick: int
    ending_tick: int
    response_time: int
    turnaround_time: int
    percentage_of_cpu_time: float
    total_running_time: int
    context_switches: int


# Metric computation
# Disclaimer: still not the best use of classes but im keeping it tysm sir juancho
class MetricComputer:
    def get_ticks_with_pid(self, tick_log: Sequence[TickState], pid: int) -> Sequence[TickState]:
        return [ts for ts in tick_log if ts.is_pid_present(pid)]

    def get_arrival_tick(self, tick_log: Sequence[TickState], pid: int) -> int:
        for ts in self.get_ticks_with_pid(tick_log, pid):
            st = next((p.state for p in ts.processes if p.pid == pid), None)
            if st in (State.RUNNABLE, State.RUNNING):
                return ts.tick
        raise RuntimeError(f"PID {pid} has no arrival tick")

    def get_first_execution_tick(self, tick_log: Sequence[TickState], pid: int) -> int:
        for ts in self.get_ticks_with_pid(tick_log, pid):
            st = next((p.state for p in ts.processes if p.pid == pid), None)
            if st == State.RUNNING:
                return ts.tick
        raise RuntimeError(f"PID {pid} has no first execution tick")

    def get_ending_tick(self, tick_log: Sequence[TickState], pid: int) -> int:
        for ts in self.get_ticks_with_pid(tick_log, pid):
            st = next((p.state for p in ts.processes if p.pid == pid), None)
            if st == State.ZOMBIE:
                return ts.tick
        raise RuntimeError(f"PID {pid} has no ending tick")

    def get_running_times(self, tick_log: Sequence[TickState], pid: int) -> Sequence[int]:
        running_times: list[int] = []
        pairs = list(zip(tick_log, tick_log[1:]))
        for cur_ts, next_ts in pairs:
            st = next((p.state for p in cur_ts.processes if p.pid == pid), None)
            if st == State.RUNNING:
                running_times.append(next_ts.tick - cur_ts.tick)
        return running_times

    def get_total_running_time(self, tick_log: Sequence[TickState], pid: int) -> int:
        return sum(self.get_running_times(tick_log, pid))

    def get_percentage_of_cpu_time(self, tick_log: Sequence[TickState], pid: int) -> float:
        if not tick_log:
            return 0.0
        first = tick_log[0].tick
        last = tick_log[-1].tick
        duration = max(1, last - first)
        total_running = self.get_total_running_time(tick_log, pid)
        return total_running / duration

    def get_context_switches(self, tick_log: Sequence[TickState], pid: int) -> int:
        return sum(1 for ts in self.get_ticks_with_pid(tick_log, pid)
                   if next((p.state for p in ts.processes if p.pid == pid), None) == State.RUNNING)

    def get_process_metrics(self, tick_log: Sequence[TickState], pid: int, program: str, policy: str, run: int) -> ProcessMetrics:
        arrival = self.get_arrival_tick(tick_log, pid)
        first_exec = self.get_first_execution_tick(tick_log, pid)
        ending = self.get_ending_tick(tick_log, pid)
        response = first_exec - arrival
        turnaround = ending - arrival
        total_run = self.get_total_running_time(tick_log, pid)
        pct_cpu = self.get_percentage_of_cpu_time(tick_log, pid)
        cs = self.get_context_switches(tick_log, pid)

        return ProcessMetrics(
            pid=pid,
            program=program,
            policy=policy,
            run=run,
            first_execution_tick=first_exec,
            arrival_tick=arrival,
            ending_tick=ending,
            response_time=response,
            turnaround_time=turnaround,
            percentage_of_cpu_time=pct_cpu,
            total_running_time=total_run,
            context_switches=cs,
        )



def find_log_files(log_dir: str) -> list[str]:
    if not os.path.isdir(log_dir):
        raise RuntimeError(f"Log directory '{log_dir}' not found.")
    files = [os.path.join(log_dir, f) for f in os.listdir(log_dir)
             if os.path.isfile(os.path.join(log_dir, f)) and f.endswith(".txt")]
    return sorted(files)

# get_relevant_lines but pattern matches number and pipe instead
def get_schedlog_lines(lines: Sequence[str]) -> list[str]:
    ret = []
    for line in lines:
        s = line.strip()
        if not s:
            continue
        if re.match(r"^\d+\|", s):
            ret.append(s)
    return ret


def parse_tick_states_from_lines(lines: Sequence[str]) -> list[TickState]:
    states: list[TickState] = []
    for line in lines:
        try:
            ts = TickState.from_schedlog_line(line)
            states.append(ts)
        except Exception:
            continue
    states.sort(key=lambda s: s.tick)
    return states


def collect_metrics_from_file(path: str) -> list[ProcessMetrics]:
    """
    Expects the following filename convention: <POLICY>-<PROGRAM>-<run>.txt
    It parses the schedlog lines and attempt to find PIDs that correspond to the program.
    Returns one ProcessMetrics per id in a list.
    """
    base = os.path.basename(path)
    m = re.match(r"^(?P<policy>[^-]+)-(?P<program>[^-]+)-(?P<run>\d+)\.txt$", base)
    if not m:
        print(f"Unrecognized file name encounted, skipping: {base}")
        return []

    policy = m.group("policy")
    program = m.group("program")
    run = int(m.group("run"))

    with open(path, "r", errors="ignore") as f:
        raw = f.readlines()

    sched_lines = get_schedlog_lines(raw)
    if not sched_lines:
        print(f"No schedlog lines found in {path}")
        return []

    tick_states = parse_tick_states_from_lines(sched_lines)
    if not tick_states:
        print(f"No tick states parsed in {path}")
        return []

    # find candidate PIDs whose process name matches the program token
    candidate_pids = set()
    for ts in tick_states:
        for p in ts.processes:
            if p.name == program or p.name.startswith(program):
                candidate_pids.add(p.pid)
    if not candidate_pids:
        for ts in tick_states:
            for p in ts.processes:
                if program in p.name:
                    candidate_pids.add(p.pid)

    mcomp = MetricComputer()
    rows: list[ProcessMetrics] = []
    for pid in sorted(candidate_pids):
        pid_ticks = [ts for ts in tick_states if ts.is_pid_present(pid)]
        try:
            pm = mcomp.get_process_metrics(pid_ticks, pid, program, policy, run)
            rows.append(pm)
        except RuntimeError as e:
            # missing some events (arrival / running / zombie) -> skip with warning
            print(f"Skipping pid {pid} in {base}: {e}")
            continue

    return rows


def aggregate_all_logs(log_dir: str) -> pd.DataFrame:
    files = find_log_files(log_dir)
    all_metrics: list[ProcessMetrics] = []
    for path in files:
        rows = collect_metrics_from_file(path)
        all_metrics.extend(rows)

    # convert to DataFrame
    recs = []
    for m in all_metrics:
        recs.append({
            "policy": m.policy,
            "program": m.program,
            "run": m.run,
            "pid": m.pid,
            "first_execution_tick": m.first_execution_tick,
            "arrival_tick": m.arrival_tick,
            "ending_tick": m.ending_tick,
            "response_time": m.response_time,
            "turnaround_time": m.turnaround_time,
            "total_running_time": m.total_running_time,
            "percentage_of_cpu_time": m.percentage_of_cpu_time,
            "context_switches": m.context_switches,
        })

    df = pd.DataFrame(recs)
    return df


# Statistics + plotting, separate tests to another file once confirmed that this works
def get_data_stats(df: pd.DataFrame) -> pd.DataFrame:
    rows = []
    # group by program, policy, pid
    for (program, policy, pid), group in df.groupby(["program", "policy", "pid"]):
        for metric in METRICS:
            vals = group[metric].values
            if len(vals) == 0:
                continue
            rows.append({
                "program": program,
                "policy": policy,
                "pid": int(pid),
                "metric": metric,
                "mean": float(np.mean(vals)),
                "median": float(np.median(vals)),
                "range": float(np.max(vals) - np.min(vals)),
                "sd": float(np.std(vals, ddof=1)) if len(vals) > 1 else 0.0
            })
    return pd.DataFrame(rows)


def plot(df: pd.DataFrame, outdir: str = "results_plots"):
    os.makedirs(outdir, exist_ok=True)
    sns.set_theme(style="ticks", palette="pastel")

    for program in sorted(df["program"].unique()):
        df_prog = df[df["program"] == program]
        for metric in METRICS:
            plt.figure(figsize=(8, 5))
            sns.barplot(data=df_prog, x="policy", y=metric, hue="pid", ci="sd", alpha=0.6)
            plt.title(f"{program} — {metric} (mean ± sd)")
            plt.tight_layout()
            plt.savefig(os.path.join(outdir, f"{program}-{metric}-bar.png"))
            plt.close()

            plt.figure(figsize=(8, 5))
            sns.boxplot(x="policy", y=metric, hue="pid", data=df_prog)
            plt.title(f"{program} — {metric} (boxplot)")
            plt.tight_layout()
            plt.savefig(os.path.join(outdir, f"{program}-{metric}-box.png"))
            plt.close()

    print(f"Plots saved to {outdir}/")


def run_mannwhitney_tests(df: pd.DataFrame):
    policies = sorted(df["policy"].unique())
    # this shouuuld dynamically handle the phases? except phase 6?
    # defaults to comparing RR vs MQSS and MQSS vs MLFQ if present
    comparisons = []
    if "RR" in policies and "MQSS" in policies:
        comparisons.append(("RR", "MQSS"))
    if "MQSS" in policies and "MLFQ" in policies:
        comparisons.append(("MQSS", "MLFQ"))

    for (a, b) in comparisons:
        print(f"\n=== Mann-Whitney tests: {a} vs {b} ===")
        for program in sorted(df["program"].unique()):
            for pid in sorted(df[df["program"] == program]["pid"].unique()):
                for metric in METRICS:
                    x = df[(df["policy"] == a) & (df["program"] == program) & (df["pid"] == pid)][metric]
                    y = df[(df["policy"] == b) & (df["program"] == program) & (df["pid"] == pid)][metric]
                    if len(x) < 2 or len(y) < 2:
                        print(f"{program} pid={pid} metric={metric}: not enough samples (n={len(x)}, {len(y)})")
                        continue
                    res = stats.mannwhitneyu(x, y, alternative="two-sided")
                    print(f"{program} pid={pid} metric={metric}:\tU={res.statistic:.3f}, p={res.pvalue:.6f}")


def main():
    print("Scanning logs in ", LOG_DIR)
    df = aggregate_all_logs(LOG_DIR)
    if df.empty:
        print("No data parsed. Exiting.")
        return

    # reorder columns for nicer printing
    cols = [
        "policy",
        "program",
        "run",
        "pid",
        "arrival_tick",
        "first_execution_tick",
        "ending_tick",
        "response_time",
        "turnaround_time",
        "total_running_time",
        "percentage_of_cpu_time",
        "context_switches",
    ]

    for c in ["arrival_tick", "first_execution_tick", "ending_tick"]:
        if c not in df.columns:
            df[c] = None

    print("\nParsed DataFrame (top rows):")
    with pd.option_context("display.max_rows", 20, "display.max_columns", None):
        print(df.head(40).to_string(index=False))

    stats_df = get_data_stats(df)
    stats_df.to_csv("results_stats.csv", index=False)
    print("\nSummary statistics written to results_stats.csv")

    run_mannwhitney_tests(df)


    plot(df)
    print("\nAll done.")


if __name__ == "__main__":
    main()