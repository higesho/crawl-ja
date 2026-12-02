"""本家の新しい版を日本語版に取り込むときの、C++ の衝突を機械的に解く。

  python -I ja-tools/merge_ja.py <日本語版> <本家の旧版> <本家の新版> <ファイル>...

例(0.34 → 0.35):
  python -I ja-tools/merge_ja.py ja-0.34 origin/stone_soup-0.34 origin/stone_soup-0.35 \
      crawl-ref/source/fight.cc ...

base を「本家の旧版の枝」にして 3 者マージ(git merge-file --diff3)をやり直す。
こうすると ours と base の差が日本語化の変更だけになる。衝突した箇所ごとに:

- 本家の変更がコメントと空白だけ          → 日本語版の行
- 日本語版の変更がコメントと空白だけ      → 本家の行
- 日本語版の変更が jtrans() などで包むこと(と *_j() への置き換え)だけ
                                          → 本家の行に同じ包み方を当てる
- それ以外                                → 衝突のまま残す(diff3 の印付き)

`--theirs <記録のフォルダ>` を付けると、残った箇所も本家の行を採り、日本語版・旧版・新版の
3 つを `<記録のフォルダ>/<ファイル名>.txt` に書き出す(あとで包み直して訳すときの参考)。

結果は作業ツリーのファイルに書く(カレントディレクトリがリポジトリのルート)。
最後に、ファイルごとに自動で解いた数と残った数を表示する。
"""
import re
import subprocess
import sys

sys.stdout.reconfigure(encoding='utf-8')

STR = r'"(?:[^"\\\n]|\\.)*"'
# 包み関数(1 引数)
WRAP1 = ['jtrans', 'jtransc', 'jtrans_notrim', 'jtrans_notrimc', 'jtransln', 'jtranslnc',
         'verb_j', 'verb_jc', 'adj_j', 'adj_jc', 'adv_j', 'adv_jc', 'branch_name_j',
         'branch_name_jc', 'zap_name_j', 'zap_name_jc']
# 英語版の関数 → 日本語版の関数
J_FUNCS = ['god_name', 'job_name', 'skill_name', 'species_name', 'spell_title']


def show(ref, path):
    r = subprocess.run(['git', 'show', f'{ref}:{path}'], capture_output=True)
    return r.stdout.decode('utf-8', 'surrogateescape') if r.returncode == 0 else None


def strip_comments(s):
    out, i, n = [], 0, len(s)
    while i < n:
        c = s[i]
        if c == '"' or c == "'":
            j = i + 1
            while j < n and s[j] != c:
                j += 2 if s[j] == '\\' else 1
            out.append(s[i:j + 1])
            i = j + 1
        elif s.startswith('//', i):
            j = s.find('\n', i)
            i = n if j < 0 else j
        elif s.startswith('/*', i):
            j = s.find('*/', i + 2)
            i = n if j < 0 else j + 2
        else:
            out.append(c)
            i += 1
    return ''.join(out)


def norm(s):
    return re.sub(r'\s+', '', strip_comments(s))


def find_close(s, i):
    """s[i] は '(' の直後。対応する ')' の位置を返す。"""
    depth, n = 1, len(s)
    while i < n:
        c = s[i]
        if c == '"' or c == "'":
            j = i + 1
            while j < n and s[j] != c:
                j += 2 if s[j] == '\\' else 1
            i = j + 1
            continue
        if c == '(':
            depth += 1
        elif c == ')':
            depth -= 1
            if depth == 0:
                return i
        i += 1
    return -1


def unwrap(s):
    """jtrans(x) → x、tagged_jtrans("[t]", x) → x、*_j( → *( などを外す。"""
    s = re.sub(r'^\s*#include "(database|japanese)\.h"\s*\n', '', s, flags=re.M)
    for f in J_FUNCS:
        s = re.sub(r'\b%s_jc\(([^()]*)\)' % f, r'%s(\1).c_str()' % f, s)
        s = re.sub(r'\b%s_j\(' % f, '%s(' % f, s)
    s = s.replace('species::name(', 'species_name(')
    changed = True
    while changed:
        changed = False
        for m in re.finditer(r'\b(tagged_jtransc?|%s)\(' % '|'.join(WRAP1), s):
            start, body = m.start(), m.end()
            end = find_close(s, body)
            if end < 0:
                continue
            inner = s[body:end]
            if m.group(1).startswith('tagged_jtrans'):
                mm = re.match(r'\s*%s\s*,\s*' % STR, inner)
                if not mm:
                    continue
                inner = inner[mm.end():]
            c_str = m.group(1).endswith('c')
            rep = inner + ('.c_str()' if c_str and not inner.lstrip().startswith('"') else '')
            s = s[:start] + rep + s[end + 1:]
            changed = True
            break
    return s


def wrap_map(text):
    """包まれた文字列リテラル → 包み方(リテラル→置き換え後の文字列)。"""
    m = {}
    for mm in re.finditer(r'\b(tagged_jtransc?\(\s*%s\s*,\s*|(?:%s)\(\s*)(%s)\s*\)' % (STR, '|'.join(WRAP1), STR), text):
        lit = mm.group(2)
        m.setdefault(lit, []).append(mm.group(0))
    return m


def wrap(t, local, whole):
    """本家の行 t の文字列リテラルを、日本語版と同じ包み方で包む。"""
    out, i, n = [], 0, len(t)
    wrapped_spans = [(mm.start(), mm.end()) for mm in re.finditer(
        r'\b(tagged_jtransc?|%s)\(\s*(%s\s*,\s*)?%s\s*\)' % ('|'.join(WRAP1), STR, STR), t)]
    for mm in re.finditer(STR, t):
        if any(a <= mm.start() < b for a, b in wrapped_spans):
            continue
        lit = mm.group(0)
        forms = local.get(lit) or whole.get(lit)
        if not forms:
            continue
        # 同じリテラルに包み方が複数あれば、この箇所のものを優先し、次に多いもの
        form = max(set(forms), key=forms.count)
        out.append(t[i:mm.start()])
        out.append(form)
        i = mm.end()
    out.append(t[i:])
    t = ''.join(out)
    return t


def j_funcs_used(o):
    return [f for f in J_FUNCS if re.search(r'\b%s_jc?\(' % f, o)]


def apply_j_funcs(t, funcs):
    for f in funcs:
        t = re.sub(r'\b%s\(([^()]*)\)\.c_str\(\)' % f, r'%s_jc(\1)' % f, t)
        t = re.sub(r'(?<![\w.:>])%s\(' % f, '%s_j(' % f, t)
    return t


HUNK = re.compile(r'^<<<<<<< ours\n(.*?)^\|\|\|\|\|\|\| base\n(.*?)^=======\n(.*?)^>>>>>>> theirs\n',
                  re.S | re.M)


def resolve(path, ours_ref, base_ref, theirs_ref, tmp, record=None):
    o, b, t = (show(r, path) for r in (ours_ref, base_ref, theirs_ref))
    if o is None or t is None:
        return None
    if b is None:
        b = ''
    files = []
    for name, text in (('ours', o), ('base', b), ('theirs', t)):
        p = f'{tmp}/{name}'
        with open(p, 'w', encoding='utf-8', errors='surrogateescape', newline='') as f:
            f.write(text)
        files.append(p)
    r = subprocess.run(['git', 'merge-file', '-p', '--diff3', '-L', 'ours', '-L', 'base', '-L', 'theirs',
                        *files], capture_output=True)
    merged = r.stdout.decode('utf-8', 'surrogateescape')
    whole = wrap_map(o)
    stats = {'auto': 0, 'left': 0}

    def fix(m):
        ho, hb, ht = m.group(1), m.group(2), m.group(3)
        if norm(ht) == norm(hb) or norm(ho) == norm(ht):
            stats['auto'] += 1
            return ho
        if norm(ho) == norm(hb):
            stats['auto'] += 1
            return ht
        if norm(unwrap(ho)) == norm(hb):
            res = apply_j_funcs(wrap(ht, wrap_map(ho), whole), j_funcs_used(ho))
            stats['auto'] += 1
            return res
        stats['left'] += 1
        if record is None:
            return m.group(0)
        line = merged.count('\n', 0, m.start()) + 1
        kept.append(f'=== {path} 付近の行 {line}\n--- 日本語版\n{ho}--- 本家の旧版\n{hb}--- 本家の新版(採用)\n{ht}\n')
        return ht

    kept = []
    merged = HUNK.sub(fix, merged)
    if record is not None and kept:
        import os
        os.makedirs(record, exist_ok=True)
        with open(os.path.join(record, os.path.basename(path) + '.txt'), 'w', encoding='utf-8',
                  errors='surrogateescape', newline='') as f:
            f.write(''.join(kept))
    with open(path, 'w', encoding='utf-8', errors='surrogateescape', newline='') as f:
        f.write(merged)
    return stats


def main():
    args = sys.argv[1:]
    record = None
    if '--theirs' in args:
        i = args.index('--theirs')
        record = args[i + 1]
        del args[i:i + 2]
    ours_ref, base_ref, theirs_ref, *paths = args
    tmp = subprocess.run(['git', 'rev-parse', '--git-path', 'merge_ja_tmp'], capture_output=True,
                         text=True).stdout.strip()
    import os
    os.makedirs(tmp, exist_ok=True)
    total = {'auto': 0, 'left': 0}
    for p in paths:
        st = resolve(p, ours_ref, base_ref, theirs_ref, tmp, record)
        if st is None:
            print(f'  飛ばした(どちらかに無い): {p}')
            continue
        for k in total:
            total[k] += st[k]
        print(f'{st["left"]:4d} 残り {st["auto"]:4d} 自動  {p}')
    print(f'合計: 自動 {total["auto"]}、残り {total["left"]}')


if __name__ == '__main__':
    main()
