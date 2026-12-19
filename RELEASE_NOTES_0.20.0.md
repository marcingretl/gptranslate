# gptranslate 0.20.0 — release notes

This version consolidates the translator used by gretl4py ahead of its
0.70 release. The C++17 `gp-executor` translates the supported gnuplot subset
into Python/Matplotlib source code; it does not execute the generated code,
render images or manage a graphical event loop.

## Highlights

- **Exact figure dimensions.** Terminal-independent `# plot-size: WIDTH,HEIGHT`
  metadata emitted by libgretl determines the figure canvas at 100 DPI. It
  takes precedence over terminal-size settings. The implementation preserves
  explicit dimensions for single plots, grid and positioned multiplots, and
  wide legends; old scripts retain automatic sizing. Regression checks
  inspect both the Agg canvas and PNG pixel dimensions, including sizes that
  expose floating-point rounding effects.
- **Version interoperability.** `gp-executor --version` reports the actual
  project version (`0.20.0`). The legacy file-based gnuplot version query,
  Windows-style query filenames and the current stdout query used by libgretl
  continue to return the compatibility value `5.4.0`, without importing
  Matplotlib or executing a general gnuplot expression.
- **Regression coverage.** The Meson suite now registers all 77 supplied
  `check_*.py` scripts (124 test cases). Ten formerly manual cases cover
  palette trajectories, compact and empty text commands, decimal-comma
  ACF/PACF input, legend layouts, pie charts, candlesticks and Sankey diagrams.
- **Existing functionality retained.** The release includes the previously
  documented support for gretl-oriented data, analytic functions, heatmaps,
  multiplots, diagnostic plots and selected contributed-package outputs.

## Verification

On 19 December 2026, the supplied source snapshot was compiled on GNU/Linux
(x86-64) with GCC 14.2.0 in C++17 mode, `-O2 -DNDEBUG -Wall -Wextra`, with the
release version macro set to `0.20.0`. No compiler warnings were emitted.
All **124/124** registered test invocations passed with Python 3.12.16,
NumPy 2.3.5 and Matplotlib 3.10.8. The test commands were run directly from
the Meson declarations because Meson/Ninja were unavailable in that audit
environment; this is not a recorded `meson test` run. Complete Meson runs
and native Windows/macOS builds for the release commit remain maintainer
release checks. Results of earlier gretl4py integration campaigns are
historical evidence, not fresh verification of this precise release commit.

## Scope and limitations

Gptranslate is not a general-purpose gnuplot interpreter. The supported
subset is driven by real gretl and contributed-package plotting workflows.
Some constructs, numerical or graphical details and GUI behavior may still
require additional work. Successful translation or figure creation does not
establish pixel equivalence with gnuplot.

**License:** GNU GPL v3 or later; see [LICENSE](LICENSE) and [AUTHORS.md](AUTHORS.md).
