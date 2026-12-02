# 0.35 取り込み後の訳の作業(サブエージェント共通の指示)

リポジトリ: `L:\project4\DCSS\crawl`(ブランチ `ja-0.35`)。本家 0.35 を日本語版(0.34)に
マージした直後で、0.35 で増えた・変わった英文がまだ訳されていない。担当のファイルだけを訳す。

## 最初に読むもの

- `ja-tools/CONVENTIONS.md`(C++ の包み方、用語、文体)。必ず従う。
- 担当ファイルが `ja-work/merge35/<ファイル名>.txt` にあれば読む。マージで本家の新しい
  コードを採った箇所の一覧で、「日本語版」の欄が 0.34 での日本語化のしかた(包み方・
  語順の組み替え・訳)。0.35 のコードに同じ考え方で当て直す。

## C++ の担当ファイルでやること

1. `python -I ja-tools/find_unwrapped.py <file>` で包まれていない英文の候補を出し、
   ソースを読んでプレイヤーに見えるものを `jtrans()` 系で包む(候補には誤検出もある。
   包まないもの: CONVENTIONS.md の「包まないもの」)。マージで本家を採った箇所
   (merge35 の記録)も、候補に出なくても見直す。
2. 訳を `crawl-ref/source/dat/database/ja/jtrans/<ソースの拡張子なし名>.txt` に足す
   (無ければ作る。書式は既存の辞書と同じ: `%%%%` 区切り、キー行、空行、訳)。
   0.34 の訳が使えるものは `python -I ja-tools/jtools.py harvest <file>` で取り込める。
   用語は `python -I ja-tools/jtools.py find <英語>` で既存の訳に合わせる。
3. `python -I ja-tools/jtools.py check <file>` で未訳 0 件、
   `python -I ja-tools/jtools.py fmt <辞書名>` で書式指定子の食い違いが無いことを確かめる。
4. データ表(`*-data.h`)の名前は、表示側で `[タグ]` 付きで引かれる。辞書
   `jtrans/data-*.txt` の既存の項目の書き方(タグ)に合わせて足す。

## 説明文・DB の担当ファイルでやること

1. `python -I ja-tools/dbtools.py todo <descript|database>/<file> 1000` で未訳・要再翻訳の
   項目を出す。
2. 訳を `ja-work/new/<file>-35.txt` に書き(書式は dbtools.py の説明どおり。
   各項目に `# en:` で今の英文を残す)、`python -I ja-tools/dbmerge.py <dir>/<file> ja-work/new/<file>-35.txt`
   で取り込む。
3. `python -I ja-tools/dbtools.py status <dir>/<file>` で未訳・要再翻訳が 0(引用文 quotes.txt の
   英語のまま残している分は除く)になったことを確かめる。

## してはいけないこと

- ビルドしない(ビルドは指示役がまとめて行う)。git のコミット・ブランチ操作をしない。
- 担当外のファイルを書き換えない(辞書の共有ファイル `data-*.txt` は担当に入っているときだけ)。
- 本家の英文のロジックを変えない(包む・日本語の語順に組み替えるための最小限の変更だけ)。

## 報告(日本語で、短く)

- 包んだ箇所の数、足した訳の数、包まずに残したもの(理由)。
- 判断に迷った訳語(英語・採った訳・候補)。
- check / fmt / status の最後の結果。
