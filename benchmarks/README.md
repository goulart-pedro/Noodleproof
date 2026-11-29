# Information on the benchmarks

For now, we're using only SMT-LIB's [2025 non-incremental benchmarks](http://zenodo.org/records/16740866) -- specifically, the QF_S and QF_SLIA files. These are being filtered as to only include the UNSAT instances, which are the ones we care about. If needed, we can later download the [2025 incremental benchmarks](https://zenodo.org/records/15493096) and the [Catalog](https://zenodo.org/records/16290040).

This file is here to explain which instances we are downloading (and that you should download if you're attempting to recreate these results). We won't track the because they can be quite big for Git (~2.5GB when uncompressed).

## Reproducing the dataset

1. Download the non-incremental QF_S and QF_SLIA benchmarks and unpack them so the layout is:
   ```
   benchmarks/non-incremental/QF_S/<family>/*.smt2
   benchmarks/non-incremental/QF_SLIA/<family>/*.smt2
   ```
2. From the repository root, run the filter script:
   ```
   scripts/filter_benchmarks.sh --dry-run   # preview: writes the list, deletes nothing
   scripts/filter_benchmarks.sh             # filter for real
   ```

## About the filter script

The script keeps a `.smt2` file only if all of these hold:

- It has `(set-info :status unsat)` (we only care about UNSAT instances)
- It contains `str.in_re`
- It uses none of the other string or integer operators (`str.++`, `str.len`, `str.at`, `str.substr`, `str.prefixof`, `str.suffixof`, `str.contains`, `str.indexof`, `str.replace*`, `str.to_int`, `str.from_int`, `str.<`, `str.is_digit`, `str.to_code`, `str.from_code`, and the older `str.to.int` / `int.to.str`)
- It declares only String constants (no Int, Bool, Real or RegLan declarations, no functions with arguments, no `define-fun` or datatypes)

This matches our current fallback scope: regular expression intersection and emptiness for `str.in_re` constraints only.

It also writes the kept paths, sorted and relative to `benchmarks/`, to `fallback-set.txt` (also tracked). It **deletes** every other `.smt2` file under `benchmarks/non-incremental`, then removes directories left empty. Deleted files can only be recovered by downloading the dataset again. It will abort without deleting anything if it doesn't find file matches (for example, if the download is in the wrong place).

On the 2025 non-incremental release, the filter scans 106,583 `.smt2` files and keeps 5,202. All of them come from `QF_S/20230329-automatark-lu` (AutomataArk real-world regex queries). If your count differs, check that you downloaded the same release.
