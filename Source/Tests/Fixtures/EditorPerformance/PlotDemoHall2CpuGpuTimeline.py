"""Plot an exported calibrated CPU/GPU frame timeline as standalone PNG/SVG."""
import argparse
import csv
from pathlib import Path
import matplotlib
matplotlib.use('Agg')
import matplotlib.pyplot as plt


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--timeline', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    rows = list(csv.DictReader(args.timeline.open(encoding='utf-8')))
    lanes = {'Render Thread': 2, 'GPU Graphics Queue': 1, 'GPU Compute Queue': 0}
    colors = {'cpu': '#536278', 'shadow': '#cf7836', 'gi': '#407d74', 'other': '#9aa9ba'}
    labels = {'Render::PrepareSubmission': 'Prepare', 'Vulkan::RecordShadowMaps': 'Shadow CPU',
        'Cascade Shadow': 'CSM', 'GI Data': 'GI Data', 'GBuffer Pass': 'GBuffer',
        'Graphics Screen Compute': 'Screen', 'Raw Opaque Lighting Pass': 'Lighting',
        'Temporal Upscale': 'DLSS'}
    fig, ax = plt.subplots(figsize=(13, 4.1), dpi=150)
    cpu_end = 0
    for row in rows:
        name, track = row['name'], row['track']
        start, end = float(row['beginMs']), float(row['endMs'])
        y = lanes[track]
        if name == 'Render::ExecuteFrame':
            cpu_end = end
            ax.barh(y, end-start, left=start, height=.53, color='#eef0f3', edgecolor='#b6bdc8')
            continue
        key = 'shadow' if 'Shadow' in name else 'gi' if name == 'GI Data' or 'Ray Tracing' in name else 'cpu' if y == 2 else 'other'
        ax.barh(y, end-start, left=start, height=.46, color=colors[key], edgecolor='white', linewidth=.4)
        if end-start > .85:
            ax.text((start+end)/2, y, labels.get(name, 'DDGI' if name == 'Ray Tracing' else name.replace(' Pass', '')),
                    ha='center', va='center', fontsize=7, color='white' if key != 'other' else '#122033')
    ax.axvline(cpu_end, color='#536278', linestyle='--', linewidth=1)
    prepare_end = next(float(r['endMs']) for r in rows if r['name'] == 'Render::PrepareSubmission')
    trace_begin = next(float(r['beginMs']) for r in rows if r['name'] == 'Vulkan::RecordGITrace')
    ax.text((prepare_end+trace_begin)/2, 2, 'Other preparation / recording', ha='center', va='center', fontsize=7, color='#536278')
    ax.text(cpu_end+.15, 2.38, f'CPU recording end {cpu_end:.2f} ms', fontsize=8, color='#536278')
    ax.set_yticks([2, 1, 0], ['CPU Render', 'GPU Graphics', 'GPU Compute'])
    ax.set_ylim(-.55, 2.75)
    ax.set_xlim(0, max(float(r['endMs']) for r in rows)+.6)
    ax.set_xlabel('Milliseconds from this frame\'s CPU render start (calibrated host clock)')
    ax.set_title(f'DemoHall2 Play: one retained steady-tail frame {rows[0]["frame"]}', loc='left', fontsize=13, weight='bold')
    ax.grid(axis='x', alpha=.18)
    ax.set_axisbelow(True)
    for side in ['top', 'right', 'left']:
        ax.spines[side].set_visible(False)
    fig.text(.02, .02, 'Two frames in flight: horizontal extent is latency, not frame interval. Bars overlap across queues; do not add them.\n'
             'Whole-window costs and distributions are reported separately. Unlabelled bars are short passes.', fontsize=8, color='#536278')
    fig.tight_layout(rect=(0, .12, 1, 1))
    args.output.parent.mkdir(parents=True, exist_ok=True)
    for extension in ['png', 'svg']:
        fig.savefig(args.output.with_suffix('.'+extension), facecolor='white')
    plt.close(fig)


if __name__ == '__main__':
    main()
