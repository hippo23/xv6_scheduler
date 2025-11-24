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

METRICS = (
    "context_switches",
    "response_time",
    "total_running_time",
    "turnaround_time",
    "percentage_of_cpu_time",
)

RAW_CSV = "results_raw.csv"


def load_data():
    try:
        df = pd.read_csv(RAW_CSV)
    except FileNotFoundError:
        raise RuntimeError(
            f"Cannot find {RAW_CSV}. Was results.py not run?"
        )
    return df


def detect_policy_pairs(policies):
    pairs = []

    if "RR" in policies and "MQSS" in policies:
        pairs.append(("RR", "MQSS"))
    if "MQSS" in policies and "MLFQ" in policies:
        pairs.append(("MQSS", "MLFQ"))

    return pairs


def run_tests(df: pd.DataFrame):
    policies = sorted(df["policy"].unique())
    pairs = detect_policy_pairs(policies)

    if not pairs:
        print("No valid policy comparison pairs found.")
        return

    print("Will run tests for the follwing pairs:", pairs)

    for (a, b) in pairs:
        print(f"\n=== Mann–Whitney U Tests: {a} vs {b} ===")

        for program in sorted(df["program"].unique()):
            df_prog = df[df["program"] == program]

            for pid in sorted(df_prog["pid"].unique()):
                df_pid = df_prog[df_prog["pid"] == pid]

                for metric in METRICS:
                    x = df_pid[df_pid["policy"] == a][metric]
                    y = df_pid[df_pid["policy"] == b][metric]

                    result = stats.mannwhitneyu(
                        x, y, alternative="two-sided"
                    )

                    print(
                        f"{program} pid={pid} metric={metric}: "
                        f"U={result.statistic:.3f}, p={result.pvalue:.6f}"
                    )


def main():
    df = load_data()
    run_tests(df)


if __name__ == "__main__":
    main()