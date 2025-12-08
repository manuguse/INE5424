#!/usr/bin/env python3
"""
Analyze message delays from P6 test logs.

Parses log files from logs/p6/vm*.log and calculates:
- Minimum delay
- Maximum delay
- Average delay
- Standard deviation
- Delay distribution by message type

Uses PTP offset from Gateway logs to correct Component timestamps.

Usage:
    python scripts/analyze_delays.py [logs_dir]

    logs_dir: Directory containing vm*.log files (default: logs/p6)

Output:
    Creates logs/p6/delay_analysis.txt with formatted results
"""

import re
import sys
import os
from pathlib import Path
from dataclasses import dataclass
from datetime import datetime
from typing import List, Dict, Optional, Tuple, TextIO
import statistics

@dataclass
class RecvMessage:
    """Represents a received message with timing info."""
    vm_id: int
    component_id: int
    local_ts: int      # Local timestamp (us) - raw steady_clock, needs PTP offset
    msg_ts: int        # Original message timestamp (us) - already PTP-synchronized
    delay_us: int      # Delay calculated in C++ (incorrect if no PTP offset)
    msg_type: int      # Message type (0=RESPONSE, 1=INTEREST, 3=KEYDIST)
    data_type: int     # Data type
    total_count: int   # Running count of received messages
    line_number: int = 0  # Line number in log file (for ordering)
    corrected_delay_us: Optional[int] = None  # Delay after applying PTP offset
    offset_used: Optional[int] = None  # Which offset was applied

@dataclass
class GatewayOffset:
    """PTP offset from Gateway status line."""
    vm_id: int
    second: int        # Runtime second [Xs]
    offset_us: int     # PTP clock offset in microseconds
    line_number: int = 0  # Line number in log file (for ordering)

# Regex pattern for Component RECV messages:
# [Component X] RECV local_ts=123us msg_ts=456us delay=789us msg_type=0 data_type=1 (total=N)
RECV_PATTERN = re.compile(
    r'\[Component (\d+)\] RECV local_ts=(\d+)us msg_ts=(\d+)us delay=(-?\d+)us '
    r'msg_type=(\d+) data_type=(\d+) \(total=(\d+)\)'
)

# Regex pattern for Gateway status lines:
# [1s] Gateway VM4 | Q=NORTH | sync=Y | key=0xdfeac0d1 | off=-182402us
GATEWAY_PATTERN = re.compile(
    r'\[(\d+)s\] Gateway VM(\d+).*off=(-?\d+)us'
)

# Message type names
MSG_TYPES = {
    0: "RESPONSE",
    1: "INTEREST",
    2: "PTP",
    3: "KEYDIST",
    255: "SHUTDOWN"
}

class OutputWriter:
    """Writes to both console and file."""
    def __init__(self, file_path: Optional[Path] = None):
        self.file: Optional[TextIO] = None
        if file_path:
            self.file = open(file_path, 'w', encoding='utf-8')

    def write(self, text: str = ""):
        print(text)
        if self.file:
            self.file.write(text + "\n")

    def close(self):
        if self.file:
            self.file.close()

def parse_log_file(filepath: Path, vm_id: int) -> Tuple[List[RecvMessage], List[GatewayOffset]]:
    """Parse a single VM log file and extract receive messages and gateway offsets.

    Preserves line numbers to allow finding the most recent offset before each message.
    """
    messages = []
    offsets = []

    try:
        with open(filepath, 'r', encoding='utf-8', errors='ignore') as f:
            for line_num, line in enumerate(f, 1):
                # Try to match Component RECV
                recv_match = RECV_PATTERN.search(line)
                if recv_match:
                    msg = RecvMessage(
                        vm_id=vm_id,
                        component_id=int(recv_match.group(1)),
                        local_ts=int(recv_match.group(2)),
                        msg_ts=int(recv_match.group(3)),
                        delay_us=int(recv_match.group(4)),
                        msg_type=int(recv_match.group(5)),
                        data_type=int(recv_match.group(6)),
                        total_count=int(recv_match.group(7)),
                        line_number=line_num
                    )
                    messages.append(msg)
                    continue

                # Try to match Gateway status
                gw_match = GATEWAY_PATTERN.search(line)
                if gw_match:
                    offset = GatewayOffset(
                        vm_id=vm_id,
                        second=int(gw_match.group(1)),
                        offset_us=int(gw_match.group(3)),
                        line_number=line_num
                    )
                    offsets.append(offset)

    except Exception as e:
        print(f"Error reading {filepath}: {e}")

    return messages, offsets

def apply_ptp_correction(messages: List[RecvMessage], offsets: List[GatewayOffset]) -> int:
    """
    Apply PTP offset correction to message delays.

    For each message, finds the most recent Gateway offset BEFORE that message
    (based on line numbers in the log file). This handles quadrant changes correctly.

    The Component's local_ts is raw steady_clock time (no PTP offset).
    To get real delay: corrected_local_ts = local_ts + ptp_offset
    Real delay = corrected_local_ts - msg_ts

    Returns the number of messages corrected.
    """
    if not offsets:
        return 0

    # Group offsets by VM and sort by line number
    offsets_by_vm: Dict[int, List[GatewayOffset]] = {}
    for offset in offsets:
        if offset.vm_id not in offsets_by_vm:
            offsets_by_vm[offset.vm_id] = []
        offsets_by_vm[offset.vm_id].append(offset)

    # Sort offsets by line number for each VM
    for vm_id in offsets_by_vm:
        offsets_by_vm[vm_id].sort(key=lambda o: o.line_number)

    corrected_count = 0

    for msg in messages:
        vm_offsets = offsets_by_vm.get(msg.vm_id)
        if not vm_offsets:
            continue

        # Find the most recent offset BEFORE this message (by line number)
        # This ensures we use the correct offset even after quadrant changes
        recent_offset = None
        for offset in vm_offsets:
            if offset.line_number < msg.line_number:
                recent_offset = offset
            else:
                break  # Offsets are sorted, no need to continue

        if recent_offset is None:
            # No offset before this message, use the first one available
            recent_offset = vm_offsets[0]

        # Correct the local timestamp and recalculate delay
        corrected_local_ts = msg.local_ts + recent_offset.offset_us
        msg.corrected_delay_us = corrected_local_ts - msg.msg_ts
        msg.offset_used = recent_offset.offset_us
        corrected_count += 1

    return corrected_count

def analyze_delays(messages: List[RecvMessage], use_corrected: bool = True) -> Optional[Dict]:
    """Calculate delay statistics from messages (all values in microseconds)."""
    if not messages:
        return None

    # Choose which delay values to use
    if use_corrected:
        delays = [m.corrected_delay_us for m in messages if m.corrected_delay_us is not None]
    else:
        delays = [m.delay_us for m in messages]

    if not delays:
        return None

    # Filter out obvious outliers:
    # - Negative delays are physically impossible
    # - Delays > 1 second (1,000,000 us) are unrealistic for V2X
    valid_delays = [d for d in delays if 0 <= d <= 1_000_000]

    if not valid_delays:
        return None

    return {
        'count': len(valid_delays),
        'min_us': min(valid_delays),
        'max_us': max(valid_delays),
        'avg_us': statistics.mean(valid_delays),
        'median_us': statistics.median(valid_delays),
        'stdev_us': statistics.stdev(valid_delays) if len(valid_delays) > 1 else 0,
    }

def analyze_by_type(messages: List[RecvMessage], use_corrected: bool = True) -> Dict[int, Dict]:
    """Analyze delays grouped by message type."""
    by_type: Dict[int, List[RecvMessage]] = {}

    for msg in messages:
        if msg.msg_type not in by_type:
            by_type[msg.msg_type] = []
        by_type[msg.msg_type].append(msg)

    results = {}
    for msg_type, msgs in by_type.items():
        stats = analyze_delays(msgs, use_corrected)
        if stats:
            results[msg_type] = stats

    return results

def analyze_by_vm(messages: List[RecvMessage], use_corrected: bool = True) -> Dict[int, Dict]:
    """Analyze delays grouped by VM."""
    by_vm: Dict[int, List[RecvMessage]] = {}

    for msg in messages:
        if msg.vm_id not in by_vm:
            by_vm[msg.vm_id] = []
        by_vm[msg.vm_id].append(msg)

    results = {}
    for vm_id, msgs in sorted(by_vm.items()):
        stats = analyze_delays(msgs, use_corrected)
        if stats:
            results[vm_id] = stats

    return results

def print_stats(out: OutputWriter, stats: Optional[Dict], title: str):
    """Pretty print statistics (all in microseconds)."""
    if not stats:
        out.write(f"\n{title}: No data")
        return

    out.write(f"\n{title}")
    out.write("=" * 60)
    out.write(f"  Messages:  {stats['count']}")
    out.write(f"  Min delay: {stats['min_us']:>12} us")
    out.write(f"  Max delay: {stats['max_us']:>12} us")
    out.write(f"  Avg delay: {stats['avg_us']:>12.0f} us")
    out.write(f"  Median:    {stats['median_us']:>12.0f} us")
    out.write(f"  Std dev:   {stats['stdev_us']:>12.0f} us")

def print_offset_summary(out: OutputWriter, all_offsets: List[GatewayOffset]):
    """Print summary of PTP offsets found."""
    if not all_offsets:
        out.write("\n[!] No PTP offsets found in Gateway logs")
        out.write("    Delays will use raw timestamps (likely incorrect)")
        return

    # Group by VM
    by_vm: Dict[int, List[int]] = {}
    for offset in all_offsets:
        if offset.vm_id not in by_vm:
            by_vm[offset.vm_id] = []
        by_vm[offset.vm_id].append(offset.offset_us)

    out.write("")
    out.write("=" * 70)
    out.write("  PTP OFFSET SUMMARY (from Gateway logs)")
    out.write("=" * 70)
    out.write(f"  {'VM':<10} {'Samples':>10} {'Avg (us)':>15} {'StdDev (us)':>15}")
    out.write("-" * 70)

    for vm_id, offsets in sorted(by_vm.items()):
        avg = statistics.mean(offsets)
        stdev = statistics.stdev(offsets) if len(offsets) > 1 else 0
        out.write(f"  VM{vm_id:<7} {len(offsets):>10} {avg:>15.0f} {stdev:>15.0f}")

def main():
    # Determine logs directory
    if len(sys.argv) > 1:
        logs_dir = Path(sys.argv[1])
    else:
        # Default to logs/p6 relative to script location
        script_dir = Path(__file__).parent.parent
        logs_dir = script_dir / "logs" / "p6"

    if not logs_dir.exists():
        print(f"Error: Logs directory not found: {logs_dir}")
        sys.exit(1)

    # Create output file
    output_file = logs_dir / "delay_analysis.txt"
    out = OutputWriter(output_file)

    # Header
    out.write("=" * 70)
    out.write("  V2X MESSAGE DELAY ANALYSIS")
    out.write("=" * 70)
    out.write(f"  Generated: {datetime.now().strftime('%Y-%m-%d %H:%M:%S')}")
    out.write(f"  Logs dir:  {logs_dir}")
    out.write("=" * 70)

    # Parse all VM log files
    all_messages: List[RecvMessage] = []
    all_offsets: List[GatewayOffset] = []

    out.write("")
    out.write("  Parsing log files...")
    out.write("-" * 70)

    for log_file in sorted(logs_dir.glob("vm*.log")):
        # Extract VM ID from filename (vm0.log -> 0)
        try:
            vm_id = int(log_file.stem.replace("vm", ""))
        except ValueError:
            continue

        # Only analyze vehicle logs (VM4+), RSUs don't have Components
        if vm_id < 4:
            continue

        messages, offsets = parse_log_file(log_file, vm_id)
        all_messages.extend(messages)
        all_offsets.extend(offsets)
        out.write(f"  {log_file.name}: {len(messages):>4} RECV messages, {len(offsets):>3} Gateway offsets")

    if not all_messages:
        out.write("\n[ERROR] No RECV messages found in logs.")
        out.write("Make sure to run the test first: make run_qemu_test_p6")
        out.close()
        sys.exit(1)

    out.write("-" * 70)
    out.write(f"  Total messages: {len(all_messages)}")
    out.write(f"  Total offsets:  {len(all_offsets)}")

    # Print offset summary
    print_offset_summary(out, all_offsets)

    # Apply PTP correction
    corrected = apply_ptp_correction(all_messages, all_offsets)
    if corrected > 0:
        out.write(f"\n  [OK] Applied PTP correction to {corrected} messages")
        use_corrected = True
    else:
        out.write("\n  [!] Could not apply PTP correction, using raw delays")
        use_corrected = False

    # Overall statistics
    overall_stats = analyze_delays(all_messages, use_corrected)
    title = "  OVERALL DELAY STATISTICS"
    if use_corrected:
        title += " (PTP-corrected)"
    print_stats(out, overall_stats, title)

    # Statistics by message type
    out.write("")
    out.write("=" * 70)
    out.write("  DELAY BY MESSAGE TYPE")
    out.write("=" * 70)

    by_type = analyze_by_type(all_messages, use_corrected)
    for msg_type, stats in sorted(by_type.items()):
        type_name = MSG_TYPES.get(msg_type, f"TYPE_{msg_type}")
        print_stats(out, stats, f"  {type_name} (type={msg_type})")

    # Statistics by VM
    out.write("")
    out.write("=" * 70)
    out.write("  DELAY BY VEHICLE")
    out.write("=" * 70)

    by_vm = analyze_by_vm(all_messages, use_corrected)
    for vm_id, stats in sorted(by_vm.items()):
        vehicle_num = vm_id - 3  # VM4 = Vehicle 1
        print_stats(out, stats, f"  Vehicle {vehicle_num} (VM{vm_id})")

    # Summary table
    out.write("")
    out.write("=" * 70)
    out.write("  SUMMARY TABLE (all values in microseconds)")
    out.write("=" * 70)
    out.write(f"  {'Vehicle':<12} {'Count':>8} {'Min':>12} {'Max':>12} {'Avg':>12} {'StdDev':>12}")
    out.write("-" * 70)

    for vm_id, stats in sorted(by_vm.items()):
        vehicle_num = vm_id - 3
        out.write(f"  Vehicle {vehicle_num:<4} {stats['count']:>8} {stats['min_us']:>12} "
                  f"{stats['max_us']:>12} {stats['avg_us']:>12.0f} {stats['stdev_us']:>12.0f}")

    if overall_stats:
        out.write("-" * 70)
        out.write(f"  {'TOTAL':<12} {overall_stats['count']:>8} {overall_stats['min_us']:>12} "
                  f"{overall_stats['max_us']:>12} {overall_stats['avg_us']:>12.0f} {overall_stats['stdev_us']:>12.0f}")

    # Show sample of corrected vs raw delays
    if use_corrected:
        out.write("")
        out.write("=" * 70)
        out.write("  SAMPLE: RAW vs CORRECTED DELAYS (first 10 RESPONSE messages)")
        out.write("=" * 70)
        response_msgs = [m for m in all_messages if m.msg_type == 0 and m.corrected_delay_us is not None][:10]
        if response_msgs:
            out.write(f"  {'VM':<6} {'Raw (us)':>15} {'Corrected (us)':>15} {'Diff (us)':>15}")
            out.write("-" * 70)
            for msg in response_msgs:
                diff = msg.corrected_delay_us - msg.delay_us
                out.write(f"  VM{msg.vm_id:<4} {msg.delay_us:>15} {msg.corrected_delay_us:>15} {diff:>15}")

    # Footer
    out.write("")
    out.write("=" * 70)
    out.write(f"  Results saved to: {output_file}")
    out.write("=" * 70)

    out.close()

if __name__ == "__main__":
    main()