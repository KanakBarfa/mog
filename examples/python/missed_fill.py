"""Rewind a missed fill and compare cancel/replace with keeping the original quote."""

import mog

STRATEGY_REF_START = 1 << 62
ORIGINAL_REF = STRATEGY_REF_START + 1
REPLACEMENT_REF = STRATEGY_REF_START + 2
IOC_REF = STRATEGY_REF_START + 3
BID_TICK = 1000
QUOTE_QTY = 10
EXTERNAL_QTY = 60
IOC_QTY = 10


def main():
    recorded = mog.TimeTravelSession(
        arena_capacity=256, lo_tick=0, hi_tick=4000, page_pool=8, event_capacity=1024
    )
    recorded.set_stp_mode(mog.StpMode.cancel_newest)
    recorded.seed_external(1, "B", 20, BID_TICK)
    recorded.submit(ORIGINAL_REF, "B", QUOTE_QTY, BID_TICK, mog.SimOrderType.day_limit, 100)
    recorded.drain()
    recorded.seed_external(2, "B", 40, BID_TICK)

    # Record a cancel/replace at the same price and size, followed by a sell.
    before_replace = recorded.op_count()
    if not recorded.replace_strategy(ORIGINAL_REF, REPLACEMENT_REF, QUOTE_QTY, BID_TICK).ok:
        raise RuntimeError("quote replacement failed")
    replacement_ahead = recorded.queue_ahead_of(REPLACEMENT_REF)
    recorded.apply_external("B", BID_TICK, EXTERNAL_QTY)

    # Rewind to the replacement and fork a branch that keeps the original quote.
    recorded.seek(before_replace)
    kept = recorded.fork_at(recorded.cursor())
    original_ahead = kept.queue_ahead_of(ORIGINAL_REF)
    recorded.seek(recorded.op_count())
    kept.apply_external("B", BID_TICK, EXTERNAL_QTY)

    print(f"Rewound to operation {before_replace}, before cancel/replace.")
    print(f"External sell in both branches: {EXTERNAL_QTY} units at {BID_TICK} ticks.")
    branches = (
        ("Cancel/replace", recorded, replacement_ahead),
        ("Keep original", kept, original_ahead),
    )
    for label, branch, ahead in branches:
        fills = ", ".join(
            f"{fill.qty} units at {fill.price_ticks} ticks" for fill in branch.sim().reports()
        )
        print(f"{label}: {ahead} units ahead before the sell, passive fills: {fills or 'none'}")

    # The external sell emits fill reports. An identical IOC lets us compare decisions.
    for _, branch, _ in branches:
        branch.submit(IOC_REF, "S", IOC_QTY, BID_TICK, mog.SimOrderType.ioc, 200)
        branch.drain()

    index = mog.first_decision_divergence(recorded, kept)
    if index == -1:
        raise RuntimeError("expected the IOC decisions to differ")
    print(f"First differing decision at index {index} ({IOC_QTY}-unit IOC sell):")
    for label, branch, _ in branches:
        decision = branch.sim().decisions()[index]
        print(f"  {label}: {decision.filled_qty} filled, {decision.cancelled_qty} canceled")


if __name__ == "__main__":
    main()
