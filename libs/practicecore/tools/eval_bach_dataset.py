# Evaluate practicecore on the Bach Violin Dataset (https://zenodo.org/records/6050245): score
# following against the dataset's note alignments, plus intonation summaries.
#
#   ROOT: a folder holding bach-violin-dataset-v1.0.zip as bvd.zip, with the non-audio files
#         extracted into ROOT/data (scores/, notes/, alignments/, info.csv). Needs ffmpeg.
#   python3 -I eval_bach_dataset.py ROOT path/to/practicecore-cli john-garner,isabella-stewart-gardner [max] [--set k=v ...]
import csv, json, os, subprocess, sys, zipfile, statistics, time
ROOT = sys.argv[1]
CLI = sys.argv[2]
sys.argv = [sys.argv[0]] + sys.argv[3:]
os.makedirs(f'{ROOT}/wav', exist_ok=True)
os.makedirs(f'{ROOT}/out', exist_ok=True)
z = zipfile.ZipFile(f'{ROOT}/bvd.zip')
names = set(z.namelist())
rows = list(csv.DictReader(open(f'{ROOT}/data/info.csv')))
want = sys.argv[1].split(',')
limit = int(sys.argv[2]) if len(sys.argv) > 2 else 999
EXTRA = sys.argv[3:]

def secs(t):
    h, m, s = t.split(':'); return int(h) * 3600 + int(m) * 60 + float(s)

def score_dump(path):
    out = subprocess.run([CLI, 'score', path, '--notes'], capture_output=True, text=True).stdout.splitlines()
    order = [int(x) for x in out[0].split(',')[1:]]
    mstart = [float(x) for x in out[1].split(',')[1:]]
    mlen = [float(x) for x in out[2].split(',')[1:]]
    notes = list(csv.DictReader(out[3:]))
    return order, mstart, mlen, notes

results = []
done = 0
for r in rows:
    if r['collection'] not in want or done >= limit: continue
    audio = f"audio/{r['collection']}/{r['source_filename']}"
    if audio not in names: continue
    base = r['filename']
    wav = f'{ROOT}/wav/{base}.wav'
    if not os.path.exists(wav):
        src = f'{ROOT}/wav/src_' + r['source_filename']
        if not os.path.exists(src):
            open(src, 'wb').write(z.read(audio))
        subprocess.run(['ffmpeg', '-v', 'error', '-y', '-ss', str(secs(r['start'])), '-to', str(secs(r['end'])), '-i', src,
                        '-ac', '1', '-ar', '48000', '-c:a', 'pcm_f32le', wav], check=True)
    bwv = r['work'].lower()
    score = f"{ROOT}/data/scores/{bwv}/{r['score_filename']}.mxl"
    ref = '415' if r['baroque_tuning'] == '1' else '441'
    js = f'{ROOT}/out/{base}.json'
    t0 = time.time()
    p = subprocess.run([CLI, 'analyse', wav, score, '--ref', ref, '--json', js, '--quiet'] + EXTRA, capture_output=True, text=True)
    elapsed = time.time() - t0
    if p.returncode != 0:
        print(base, 'FAILED', p.stderr[-300:]); continue
    rep = json.load(open(js))
    order, mstart, mlen, snotes = score_dump(score)
    # unfolded (onset tick, midi) -> (scoreNote, occurrence)
    key = {}
    seen = {}
    t = 0.0
    bym = {}
    for n in snotes:
        bym.setdefault(int(n['measure']), []).append(n)
    for m in order:
        k = seen.get(m, 0); seen[m] = k + 1
        for n in bym.get(m, []):
            if n['grace'] == '1' or n['tie_continuation'] == '1': continue
            tick = round((t + float(n['onset_q']) - mstart[m]) * 24)
            key.setdefault((tick, int(n['midi'])), (int(n['index']), k))
        t += mlen[m]
    mine = {}
    for n in rep['notes']:
        if n['missed']: continue
        mine.setdefault(n['scoreNote'], []).append(n['start'] / rep['sampleRate'])
    for v in mine.values(): v.sort()
    gtn = list(csv.DictReader(open(f"{ROOT}/data/notes/{r['collection']}/{base}.csv")))
    gta = list(csv.DictReader(open(f"{ROOT}/data/alignments/{r['collection']}/{base}.csv")))
    errs = []; unmatched = 0; missing = 0
    for gn, ga in zip(gtn, gta):
        tick, pitch = int(gn['onset']), int(gn['pitch'])
        hit = key.get((tick, pitch)) or key.get((tick - 1, pitch)) or key.get((tick + 1, pitch))
        if not hit: unmatched += 1; continue
        idx, k = hit
        starts = mine.get(idx, [])
        if k >= len(starts):
            missing += 1; continue
        errs.append(abs(starts[k] - float(ga['start'])))
    s = rep['summary']
    within = lambda x: sum(e <= x for e in errs) / max(1, len(errs))
    res = dict(rec=base, dur=s['durationSeconds'], secs=elapsed, gt=len(gtn), unmatched=unmatched, missing=missing,
               med_ms=1000 * statistics.median(errs) if errs else -1, w50=within(0.05), w100=within(0.1), w250=within(0.25),
               passes=s['passes'], cov=s['scoreCoverage'], judged=s['notesJudged'], in10=s['shareWithin10'],
               in20=s['shareWithin20'], meanabs=s['meanAbsCents'], A=s['estimatedReferenceHz'], wrong=s['wrongNotes'],
               findings=[f['title'] for f in rep['findings']][:4])
    results.append(res)
    done += 1
    print(f"{base:38s} {s['durationSeconds']:6.0f}s run {elapsed:5.1f}s | GT {len(gtn):5d} unm {unmatched:4d} miss {missing:4d} | "
          f"onset med {res['med_ms']:5.0f} ms  <50 {res['w50']:.2f} <100 {res['w100']:.2f} <250 {res['w250']:.2f} | passes {s['passes']} "
          f"| judged {s['notesJudged']} in10 {s['shareWithin10']:.2f} in20 {s['shareWithin20']:.2f} |dev| {s['meanAbsCents']:.1f} A {s['estimatedReferenceHz']:.1f} wrong {s['wrongNotes']}", flush=True)
    for f in rep['findings'][:5]:
        print('     -', f['kind'], '|', f['title'], '|', f['evidence'][:150])
json.dump(results, open(f'{ROOT}/out/summary_{"_".join(want)}.json', 'w'), indent=1)
