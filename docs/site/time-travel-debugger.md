# Time-travel debugger

Every backtest is a deterministic function of its inputs, so MOG never
snapshots state to travel in time - it replays. `TimeTravelSession` (C++:
`include/mog/TimeTravel.hpp`, Python: `mog.TimeTravelSession`) journals each
causal call into an operation log and rebuilds the past by re-running it.

## Core ideas

- **Record**: seed/submit/stp/drain/apply_external/advance_time/cancel/
  replace are journaled as ops and applied to a live simulator.
- **Seek**: `seek(k)` moves the cursor anywhere in history. Rewinds rebuild
  from scratch; fast-forwards apply incrementally. Postcondition either way:
  state equals sequential application of `ops[0..k)`.
- **Fork**: `fork_at(k)` hands the prefix `[0..k)` to an independent branch.
  Different suffix, different world: that is counterfactual replay v1.
- **Compare**: `first_decision_divergence(a, b)` returns the first index
  where two branches' decision streams disagree (`-1` in Python when equal).
- **Report**: `export_report()` renders a deterministic markdown timeline -
  ops, decisions, fills, trades, book L2, trace digest. Identical logs
  produce byte-identical text, so reports are golden-testable.

Determinism carries over untouched because the simulator's seeded RNG is
consumed strictly in op order: replaying identical prefixes reproduces
identical traces bit-for-bit.

## Debugging a missed fill

A 10-unit bid rests at 1,000 ticks behind 20 units of market liquidity. Another
40 units join behind it. The strategy replaces the bid at the same price and
size, which sends it to the tail with 60 units ahead.

Run the walkthrough from the repository root with `mog` installed.

```sh
python examples/python/missed_fill.py
```

The script records the replacement and a 60-unit external sell, rewinds with
`seek()`, and uses `fork_at()` to keep the original bid in a second branch. The
same sell reaches the original bid and fills all 10 units. The replacement
misses that fill because the 60 units ahead absorb the entire sell.

`sim().reports()` shows those passive fills. To demonstrate decision comparison,
the script then submits an identical 10-unit immediate-or-cancel sell to each
branch. The cancel-newest self-trade prevention policy cancels the IOC when it
reaches the strategy's replacement bid. With the original bid already filled,
the IOC executes all 10 units against market liquidity.

```text
Rewound to operation 5, before cancel/replace.
External sell in both branches: 60 units at 1000 ticks.
Cancel/replace: 60 units ahead before the sell, passive fills: none
Keep original: 20 units ahead before the sell, passive fills: 10 units at 1000 ticks
First differing decision at index 1 (10-unit IOC sell):
  Cancel/replace: 0 filled, 10 canceled
  Keep original: 10 filled, 0 canceled
```

## CI regression corpus

The Python suite runs the missed-fill walkthrough and checks its output. A
separate adversarial self-trade scenario runs in both C++ (`timetravel` in
CTest) and Python (`TimeTravelParity` in `python/tests/test_mog.py`). It checks
replay determinism, seek equivalence at every checkpoint, fork controls with
identical suffixes, and deterministic export.

## Notes and limits

- The session is tooling, not hot path: it allocates freely; the wrapped
  simulator's zero-allocation discipline is unchanged.
- Telemetry hygiene calls (`clear_reports`, `clear_events`) are deliberately
  not journaled - they are not part of causal history.
- Rewind cost is O(history). Scenario-scale histories are tiny; if you need
  checkpointing for million-op sessions, file an RFC.
