# Evaluation suite

Versioned, rerunnable evidence. Every fidelity or performance claim in the
docs cites something this directory can reproduce.

## Arms

- **Cross-engine race** (`run-race.sh`): identical workload bytes through mog,
  hftbacktest (plain + njit) and nautilus adapters from `bench/race/`, plus
  per-order fill agreement (`agree.py`) against exact-FIFO ground truth.
  Promoted into the standing suite; results are committed, not regenerated away.
- **Ground-truth trade validation** (`ground-truth.sh`): reconstructs prints
  from E/C messages over a public ITCH capture and diffs them against a
  converted official Daily Trade file via `mog trades --diff`. Divergence
  count ≈ 0 is the end-to-end fidelity claim.
- **Touch depletion calibration** (`mog-calibrate-depletion`): fits two fixed
  share rates to one Nasdaq ITCH session and measures errors on a later session.

## Touch depletion calibration

Build the optional evaluator with zlib from the repository root.

```sh
cmake -B build/frontier -G Ninja -DMOG_PROFILE=frontier \
  -DCMAKE_CXX_COMPILER=g++-15 -DMOG_BUILD_EVAL=ON
cmake --build build/frontier --target mog-calibrate-depletion
```

Provide two distinct Nasdaq TotalView-ITCH 5.0 BinaryFILE sessions in
chronological order. The evaluator accepts raw length-prefixed bytes or gzip,
and reads from the Start of Messages frame to the first selected-symbol or
system frame at or after 12:30 Eastern. The file names identify the dates
because the ITCH session timestamps carry time of day. Keep the inputs outside
the repository. These are the files used for the AAPL study.
[Nasdaq public sample directory](https://emi.nasdaq.com/ITCH/Nasdaq%20ITCH/)

```sh
build/frontier/mog-calibrate-depletion AAPL \
  /tmp/opencode/day/study/07302019.NASDAQ_ITCH50.gz \
  /tmp/opencode/day/study/12302019.NASDAQ_ITCH50.gz
```

- Both days use 09:30 to 10:00 and 12:00 to 12:30 Eastern as half-open
  intervals. Within each, the one-minute report windows include zero-flow
  minutes. Each 100 ms step requires the market-hours system state, the
  symbol's trading state `T`, and completion of its opening cross. A step
  containing a transition into or out of eligibility is dropped.
- The observed target is the shares removed by `E` and `C` messages at the
  replayed resting order's best bid or ask immediately before the message.
  `C` uses the resting order price for the touch comparison and includes
  non-printable queue reductions after the opening cross. The book still
  processes adds, cancellations, deletes, replacements, and away-from-touch
  executions, while the target excludes those events, trade-only prints,
  auction prints, and hidden liquidity. Broken trade corrections leave the
  original queue reductions in place.
  [Nasdaq TotalView-ITCH 5.0 specification](https://www.nasdaqtrader.com/content/technicalsupport/specifications/dataproducts/NQTVITCHSpecification_5.0.pdf)
- The fitted rate for each side is eligible shares divided by eligible
  microseconds across both training periods combined. The held-out simulator
  seeds a single external order per side from displayed depth immediately
  before each eligible 100 ms step. `ExecutionSimulator::advance_time` consumes
  up to that depth with the fitted rates, using one touch level and no Hawkes
  or momentum effects. Seeds 1 through 16 are averaged for each minute.
- The output reports observed and seed-mean shares per minute, mean signed
  and absolute errors in shares, and weighted absolute percentage error
  (`sum(abs(predicted - observed)) / sum(observed)`). The SD columns describe
  variation across observed minute volumes and across the seed means for
  those minutes. A minute with zero eligible time is excluded from the
  error summary.
- This is a conditional baseline. It uses held-out quote depth at the start
  of each step and resets the simulated depth at each snapshot. Observed
  depth can change inside a step. The fit pools two periods and assumes a
  constant visible execution intensity on each side. The report measures
  aggregate shares only.

## Convention

Archive each arm under `results/<arm>/<date>-<gitsha>/` and keep reruns in
scratch space until they can be compared with the archived evidence.
