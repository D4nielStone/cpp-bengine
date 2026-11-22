#!/usr/bin/env python3
"""Paired render-only shadow diagnostics in an isolated project copy.

This changes shadow quality to diagnose cost; results do not accept an optimization.
"""
import argparse
import collections
import hashlib
import json
import os
from pathlib import Path
import platform
import shutil
import subprocess
import time
from analyze_capture import analyze, summarize


def sha(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def prepare_fixture(source, destination, mode):
    if destination.resolve().is_relative_to(source.parent.resolve()):
        raise ValueError("Benchmark output must be outside the source project")
    shutil.copytree(source.parent, destination)
    project = destination / source.name
    manifest = json.loads(project.read_text(encoding='utf-8'))
    relative = Path(manifest['scene'])
    if relative.is_absolute() or '..' in relative.parts:
        raise ValueError('Benchmark requires a project-relative scene')
    scene = destination / relative
    data = json.loads(scene.read_text(encoding='utf-8'))
    disabled = collections.Counter()
    lights = []
    for entity in data['entities']:
        components = entity['components']
        for name in ('code', 'physics', 'animation', 'sound_player', 'sound'):
            if name in components:
                disabled[name] += 1
                del components[name]
        for name in ('directional_light', 'spot_light'):
            if name in components:
                light = components[name]
                original = bool(light.get('shadows', False))
                light['shadows'] = original and (mode == 'original' or mode == name)
                lights.append(dict(entity=entity['id'], type=name, original_shadows=original,
                                   shadows=light['shadows'], resolution=light.get('shadow_resolution')))
    scene.write_text(json.dumps(data, ensure_ascii=False, indent=2), encoding='utf-8')
    return project, dict(disabled_components=dict(disabled), lights=lights,
                         fixture_scene_sha256=sha(scene), fixture_project_sha256=sha(project))


def schedule(pairs):
    for pair in range(pairs):
        for mode in (('candidate', 'baseline') if pair % 2 else ('baseline', 'candidate')):
            yield pair + 1, mode


def command_output(command):
    try:
        p = subprocess.run(command, capture_output=True, text=True, timeout=15)
        return p.stdout.strip() if not p.returncode else None
    except (OSError, subprocess.TimeoutExpired):
        return None


def environment(binary, gpu_probe):
    repo = Path(__file__).resolve().parents[2]
    cpu = platform.processor() or None
    proc = Path('/proc/cpuinfo')
    if proc.exists():
        cpu = next((x.split(':', 1)[1].strip() for x in proc.read_text().splitlines() if x.startswith('model name')), cpu)
    governor = Path('/sys/devices/system/cpu/cpu0/cpufreq/scaling_governor')
    return dict(recorded_at=time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime()),
        os=platform.platform(), cpu=cpu, binary_sha256=sha(binary),
        source_revision=command_output(['git', '-C', str(repo), 'rev-parse', 'HEAD']),
        working_tree_status=command_output(['git', '-C', str(repo), 'status', '--porcelain']),
        bgui_revision=command_output(['git', '-C', str(repo/'external/cpp-bgui'), 'rev-parse', 'HEAD']),
        gpu_probe=command_output([str(gpu_probe)]) if gpu_probe else command_output(['glxinfo', '-B']),
        governor=governor.read_text().strip() if governor.exists() else None,
        power_profile=command_output(['powerprofilesctl', 'get']),
        environment={k: os.environ.get(k) for k in ('DISPLAY','DRI_PRIME','vblank_mode','MESA_GL_VERSION_OVERRIDE')})


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--runtime', type=Path, required=True)
    p.add_argument('--project', type=Path, required=True)
    p.add_argument('--output', type=Path, required=True)
    p.add_argument('--gpu-probe', type=Path)
    p.add_argument('--candidate', choices=('off','directional_light','spot_light'), default='off')
    p.add_argument('--pairs', type=int, default=3)
    p.add_argument('--windows', type=int, default=3)
    p.add_argument('--warmup', type=int, default=120)
    p.add_argument('--samples', type=int, default=240)
    p.add_argument('--width', type=int, default=1280)
    p.add_argument('--height', type=int, default=720)
    args = p.parse_args()
    if args.pairs < 1 or args.windows < 1 or args.warmup < 120 or not 200 <= args.samples <= 240:
        p.error('Require pairs/windows >= 1, warmup >= 120, samples 200..240')
    if not 64 <= args.width <= 2048 or not 64 <= args.height <= 2048 or args.samples+args.warmup+1>3600:
        p.error('Unsupported runtime test dimensions/frame count')
    source = args.project.resolve()
    binary = args.runtime.resolve()
    args.output = args.output.resolve()
    if args.output.is_relative_to(source.parent):
        p.error("Output must be outside the source project")
    args.output.mkdir(parents=True, exist_ok=False)
    original_hash = sha(source)
    source_scene = source.parent / json.loads(source.read_text(encoding="utf-8"))["scene"]
    original_scene_hash = sha(source_scene)
    projects = {}
    manifest = dict(purpose='shadow cost diagnostics; quality differs; not optimization acceptance',
        metadata=environment(binary, args.gpu_probe.resolve() if args.gpu_probe else None), source_project=str(source), source_project_sha256=original_hash, source_scene_sha256=original_scene_hash,
        declared_conditions=dict(view='Runtime',width=args.width,height=args.height,vsync='engine requests interval 0',
                                 hidden=True,profiler='compiled on, collection on, no Profiler dock',camera='saved pose, scripts/physics disabled'),
        independent_windows=True, warmup=args.warmup, useful_frames_per_window=args.samples, runs=[])
    for name, mode in (('baseline','original'),('candidate',args.candidate)):
        project, conditions = prepare_fixture(source,args.output/name,mode)
        projects[name]=project
        manifest[name]=conditions
    (args.output/'manifest.json').write_text(json.dumps(manifest,indent=2),encoding='utf-8')
    repeats=[]
    for pair, mode in schedule(args.pairs):
        useful=[]
        for window in range(1,args.windows+1):
            name=f'pair-{pair}-{mode}-window-{window}'
            spec=args.output/(name+'.spec.json')
            capture=args.output/(name+'.json')
            raw=args.output/(name+'.raw.json')
            spec.write_text(json.dumps(dict(width=args.width,height=args.height,frames=args.warmup+args.samples+1,
                timeoutSeconds=120,specification='render-only shadow diagnostic; screenshot after timed window')),encoding='utf-8')
            env=dict(os.environ, BENGINE_PROFILE_HIDDEN='1')
            begin=time.monotonic()
            result=subprocess.run([str(binary),'--project',str(projects[mode]),'--test-spec',str(spec),
                                   '--profile-json',str(raw)],env=env,capture_output=True,text=True,timeout=130)
            if result.returncode:
                raise RuntimeError(f'{name}: runtime exited {result.returncode}; see {spec}.log')
            data=json.loads(raw.read_text(encoding='utf-8'))
            if len(data['frames']) < args.samples:
                raise RuntimeError(f'{name}: expected {args.samples} retained frames, got {len(data["frames"])}')
            data['frames']=data['frames'][-args.samples:]
            data['benchmark_run']=dict(run_id=name,pair=pair,mode=mode,independent_window=window)
            with capture.open('x',encoding='utf-8') as out: json.dump(data,out,ensure_ascii=False)
            report=analyze(data)
            (args.output/(name+'.analysis.json')).write_text(json.dumps(report,indent=2,allow_nan=False),encoding='utf-8')
            run=dict(pair=pair,mode=mode,window=window,capture=capture.name,first_id=data['frames'][0]['id'],
                     last_id=data['frames'][-1]['id'],wall_seconds=time.monotonic()-begin,
                     query_coverage=report['query_coverage'])
            manifest['runs'].append(run)
            useful.extend(f['frametime_ms'] for f in data['frames'] if f['frametime_ms']>0)
            (args.output/'manifest.json').write_text(json.dumps(manifest,indent=2,allow_nan=False),encoding='utf-8')
        repeats.append(dict(pair=pair,mode=mode,frametime_ms=summarize(useful)))
    manifest['repetitions']=repeats
    manifest['source_project_unchanged']=sha(source)==original_hash
    manifest['source_scene_unchanged']=sha(source_scene)==original_scene_hash
    manifest['binary_unchanged']=sha(binary)==manifest['metadata']['binary_sha256']
    (args.output/'manifest.json').write_text(json.dumps(manifest,indent=2,allow_nan=False),encoding='utf-8')
    print(json.dumps(repeats,indent=2))

if __name__=='__main__': main()
