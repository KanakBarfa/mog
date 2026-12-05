"""Matching and order lifecycle regressions through the installed simulator."""

import unittest

import mog

BASE = 1 << 62
LIMIT = mog.SimOrderType.day_limit
IOC = mog.SimOrderType.ioc
PEG = mog.SimOrderType.primary_peg


def simulator():
    return mog.ExecutionSimulator(arena_capacity=512, lo_tick=0, hi_tick=4000, page_pool=8)


def submit(sim, ref, side, qty, price, kind):
    sim.submit(BASE + ref, side, qty, price, kind, 100)
    sim.drain()
    return sim.decisions()[-1]


class MatchingRegressions(unittest.TestCase):
    def test_visible_fifo_before_hidden(self):
        sim = simulator()
        sim.seed_external(1, "S", 5, 1000)
        submit(sim, 1, "S", 10, 1000, PEG)
        sim.seed_external(2, "S", 20, 1000)
        self.assertEqual(submit(sim, 2, "B", 15, 1000, IOC).filled_qty, 15)
        self.assertFalse(sim.reports())
        self.assertEqual(submit(sim, 3, "B", 11, 1000, IOC).filled_qty, 11)
        self.assertEqual([report.qty for report in sim.reports()], [1])

    def test_hidden_self_trade_modes(self):
        for mode, filled, remaining, maker in [
            (mog.StpMode.none, 15, False, [10]),
            (mog.StpMode.decrement, 15, False, [10]),
            (mog.StpMode.cancel_newest, 5, True, []),
            (mog.StpMode.cancel_oldest, 5, False, []),
        ]:
            with self.subTest(mode=mode):
                sim = simulator()
                sim.set_stp_mode(mode)
                sim.seed_external(1, "S", 5, 1000)
                submit(sim, 1, "S", 10, 1000, PEG)
                result = submit(sim, 2, "B", 15, 1000, IOC)
                self.assertEqual((result.filled_qty, result.cancelled_qty), (filled, 15 - filled))
                self.assertEqual([report.qty for report in sim.reports()], maker)
                self.assertEqual(sim.cancel_strategy(BASE + 1), remaining)

    def test_hidden_only_touch(self):
        sim = simulator()
        sim.seed_external(1, "S", 5, 1000)
        submit(sim, 1, "S", 10, 1000, PEG)
        sim.apply_external("S", 1000, 5)
        self.assertEqual(submit(sim, 2, "B", 4, 999, IOC).filled_qty, 0)
        self.assertEqual(submit(sim, 3, "B", 4, 1000, IOC).filled_qty, 4)
        self.assertEqual([report.qty for report in sim.reports()], [4])

    def test_tenth_price_queue(self):
        sim = simulator()
        for i in range(10):
            sim.seed_external(i + 1, "S", 100, 1000 + i)
        submit(sim, 1, "S", 20, 1009, LIMIT)
        self.assertEqual(submit(sim, 2, "B", 901, 1009, IOC).filled_qty, 901)
        self.assertEqual(sim.queue_ahead_of(BASE + 1), 99)

    def test_references_across_ledgers(self):
        sim = simulator()
        sim.seed_external(1, "S", 5, 1000)
        submit(sim, 1, "S", 10, 1000, PEG)
        hidden_ack = submit(sim, 1, "S", 10, 1000, PEG)
        visible_ack = submit(sim, 1, "B", 5, 1000, IOC)
        self.assertEqual(visible_ack.filled_qty, 0)
        self.assertEqual(hidden_ack.kind, visible_ack.kind)
        submit(sim, 2, "B", 15, 990, LIMIT)
        self.assertFalse(sim.replace_strategy(BASE + 2, BASE + 1, 4, 990).ok)
        self.assertFalse(sim.replace_strategy(BASE + 1, BASE + 2, 4, 1000).ok)
        self.assertTrue(sim.cancel_strategy(BASE + 1))
        self.assertFalse(sim.cancel_strategy(BASE + 1))
        self.assertTrue(sim.cancel_strategy(BASE + 2))
        self.assertFalse(sim.replace_strategy(BASE + 1, BASE + 3, 4, 1000).ok)
