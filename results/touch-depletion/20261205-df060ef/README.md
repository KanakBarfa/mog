# AAPL touch depletion on two Nasdaq sessions

A constant-rate fit on July 30, 2019 yielded **0.0000995033 bid** and
**0.0001397367 ask** shares per microsecond. On December 30, 2019, the fit
underestimated opening consumption on both sides. At midday, aggregate
volume was within 11% per side, but minute-level errors were still large.

| Held-out period (Eastern) | Side | Observed shares | Simulated shares | Total signed error | Minute MAE (shares) | Minute WAPE |
|---|---|---:|---:|---:|---:|---:|
| 09:30–10:00 | Bid | 468,246 | 173,111 | −63.0% | 10,351 | 66.3% |
| 09:30–10:00 | Ask | 336,572 | 242,013 | −28.1% | 4,234 | 37.7% |
| 12:00–12:30 | Bid | 158,217 | 174,238 | +10.1% | 2,208 | 41.9% |
| 12:00–12:30 | Ask | 237,015 | 245,080 | +3.4% | 5,470 | 69.2% |

The seed-mean predictions missed the largest bursts. The 09:36 bid window
had 77,297 observed shares against 5,810 simulated. The 12:03 ask window had
40,970 against 8,288. At 12:13, the same ask model predicted 8,230 shares
against 1,911 observed. Opposing errors offset in the midday total. The
complete output includes all 60 minute windows and the standard deviations
across minute volumes. [Generated report](run.md)

The two rates pool the opening and midday training windows. On the held-out
day, the native simulator takes its touch depth from the observed book every
100 ms and averages results over seeds 1 to 16. The observed target counts
resting displayed shares executed at their current touch. Eligibility starts
after the opening cross, dropping 0.2 seconds of the training open and 0.8
seconds of the held-out open. This study measures aggregate execution volume
conditional on known depth, for one symbol and two dates. Conclusions about
full-session flow, queue replenishment, or individual fill probabilities
require separate evidence. [Methodology](../../../eval/README.md#touch-depletion-calibration)

## Reproduction

Run the optional evaluator built at `df060ef` with GCC 15.2.0 and zlib 1.3.1.
The portable and frontier outputs matched byte for byte. Both captures reach
12:30 Eastern. The byte ranges are inclusive and the hashes cover the exact
compressed prefixes used by both runs. [Nasdaq public sample directory](https://emi.nasdaq.com/ITCH/Nasdaq%20ITCH/)

| Role | Nasdaq file | Byte range | SHA-256 |
|---|---|---|---|
| Fit | [07302019.NASDAQ_ITCH50.gz](https://emi.nasdaq.com/ITCH/Nasdaq%20ITCH/07302019.NASDAQ_ITCH50.gz) | `0–1946157055` | `1d59f31dc0ba08ceafed4cbaa7812e1b238fd7cc6a75e965a27562beaeb7e23a` |
| Held out | [12302019.NASDAQ_ITCH50.gz](https://emi.nasdaq.com/ITCH/Nasdaq%20ITCH/12302019.NASDAQ_ITCH50.gz) | `0–2214592511` | `8edbc3802caa51e210d99f06a26a7a8795eb8e441a714a20e8ab74da169f5c0d` |

```sh
build/frontier/mog-calibrate-depletion AAPL \
  /tmp/opencode/day/study/07302019.NASDAQ_ITCH50.gz \
  /tmp/opencode/day/study/12302019.NASDAQ_ITCH50.gz
```
