/*
 * gptranslate -- gnuplot-to-Matplotlib translator for gretl and gretl4py
 * Copyright (C) 2026 Marcin Błażejowski
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program. If not, see <https://www.gnu.org/licenses/>.
 */

#include "gptranslate/backend.hpp"
#include <algorithm>
#include <cmath>
#include <iomanip>
#include <limits>
#include <regex>
#include <sstream>
#include <stdexcept>
namespace gptranslate {
namespace {
std::string pystr(const std::string& s) {
    std::string o = "'";
    for (char c : s) {
        if (c == '\\' || c == '\'')
            o += '\\';
        if (c == '\n') {
            o += "\\n";
            continue;
        }
        if (c == '\r') {
            o += "\\r";
            continue;
        }
        o += c;
    }
    return o + "'";
}
// Matplotlib truncates canvas dimensions to integer pixels. Correct a
// possible one-ULP undershoot when converting explicit pixels to inches.
std::string figure_size(const Document& d) {
    auto inches = [&](int pixels) {
        double value = pixels / 100.0;
        if (d.explicit_size && value * 100.0 < pixels)
            value = std::nextafter(value, std::numeric_limits<double>::infinity());
        return value;
    };
    std::ostringstream o;
    if (d.explicit_size)
        o << std::setprecision(std::numeric_limits<double>::max_digits10);
    o << inches(d.width) << "," << inches(d.height);
    return o.str();
}
// Translate gnuplot-specific color names to Matplotlib-compatible names.
// Preserve other names, including hex colors and user-defined RGB values.
std::string mpl_color(const std::string& color) {
    // Normalize gnuplot hexadecimal RGB colors to matplotlib notation.
    std::string hex;

    if (!color.empty() && color[0] == '#') {
        hex = color.substr(1);
    } else if (color.size() > 2 && color[0] == '0' && (color[1] == 'x' || color[1] == 'X')) {
        hex = color.substr(2);
    } else if ((color.size() == 6 || color.size() == 8) &&
               color.find_first_not_of("0123456789abcdefABCDEF") == std::string::npos) {
        // Accept hexadecimal RGB/RGBA colors without a prefix.
        hex = color;
    } else {
        // Translate gnuplot color names not recognized by matplotlib.
        if (color == "dark-green") {
            return "darkgreen";
        }
        // Gnuplot has a built-in web-blue; Matplotlib does not recognize it.
        if (color == "web-blue") {
            return "#0080ff";
        }
        return color;
    }

    // Remove a nested gnuplot hexadecimal prefix after '#'.
    if (hex.size() > 2 && hex[0] == '0' && (hex[1] == 'x' || hex[1] == 'X')) {
        hex.erase(0, 2);
    }

    // Gnuplot 0xAARRGGBB embeds transparency ahead of the RGB bytes. The
    // caller handles alpha separately; Matplotlib must receive six RGB digits.
    if (hex.size() == 8)
        hex.erase(0, 2);
    // Accept hexadecimal RGB values up to six digits.
    if (hex.empty() || hex.size() > 6 ||
        hex.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos) {
        return color;
    }

    // Gnuplot permits omitted leading zeros in RGB values.
    return "#" + std::string(6 - hex.size(), '0') + hex;
}
// Serialize a rectangular numeric matrix as a Python nested list.
std::string matrix_numbers(const ImageMatrix& image) {
    std::ostringstream o;
    o << std::setprecision(17) << '[';
    for (size_t r = 0; r < image.rows.size(); ++r) {
        if (r) {
            o << ',';
        }
        o << '[';
        for (size_t c = 0; c < image.rows[r].size(); ++c) {
            if (c) {
                o << ',';
            }
            // Python requires an explicit representation for nonfinite cells.
            if (std::isnan(image.rows[r][c]))
                o << "float('nan')";
            else
                o << image.rows[r][c];
        }
        o << ']';
    }
    return o.str() + ']';
}
// Emit explicit tic locations, labels, rotation, and outward tick direction.
void emit_tics(std::ostringstream& o,
               const Tics& tics,
               const std::string& axis,
               const std::string& target,
               bool unix_time = false,
               bool is_3d = false) {
    if (!tics.enabled && tics.format.empty()) {
        return;
    }
    if (!tics.explicit_tics.empty()) {
        o << target << ".set_" << axis << "ticks([";
        for (size_t i = 0; i < tics.explicit_tics.size(); ++i) {
            if (i) {
                o << ",";
            }
            // Preserve the precision of symbolic pi tick positions.
            o << std::setprecision(17) << tics.explicit_tics[i].position;
        }
        o << "], labels=[";
        for (size_t i = 0; i < tics.explicit_tics.size(); ++i) {
            if (i) {
                o << ",";
            }
            o << pystr(tics.explicit_tics[i].label);
        }
        o << "])\n";
    } else if (tics.interval) {
        if (tics.end && tics.start) {
            // A finite gnuplot tic sequence must not extend beyond its end.
            o << target << "." << axis << "axis.set_major_locator(FixedLocator([" << *tics.start
              << " + i * " << *tics.interval << " for i in range(max(0, min(10000, int(("
              << *tics.end << " - " << *tics.start << ") / " << *tics.interval
              << " + 1e-10) + 1)))]))\n";
        } else {
            o << target << "." << axis << "axis.set_major_locator(MultipleLocator("
              << *tics.interval;
            if (tics.start)
                o << ", offset=" << *tics.start;
            o << "))\n";
        }
    }
    if (!tics.format.empty()) {
        // Gnuplot's %s/%c pair means a scaled mantissa and an SI prefix.
        // Python's %-formatting interprets them as two unrelated arguments.
        if (std::regex_search(tics.format, std::regex(R"(%(?:\.[0-9]+)?s\s+%c)"))) {
            o << "def _gp_si_tick(value, pos):\n"
                 "    import math\n"
                 "    if not value: return '0'\n"
                 "    exponent = max(-24, min(24, int(math.floor(math.log10(abs(value)) / 3)) * "
                 "3))\n"
                 "    prefix = "
                 "{-24:'y',-21:'z',-18:'a',-15:'f',-12:'p',-9:'n',-6:'u',-3:'m',0:'',3:'k',6:'M',9:"
                 "'G',12:'T',15:'P',18:'E',21:'Z',24:'Y'}[exponent]\n"
                 "    return f'{value / 10**exponent:.0f} {prefix}'\n";
            o << target << "." << axis << "axis.set_major_formatter(FuncFormatter(_gp_si_tick))\n";
        } else if (unix_time) {
            // Keep Unix seconds as axis coordinates, so ranges and explicit tics
            // remain in gnuplot units; only convert values when formatting labels.
            o << target << "." << axis << "axis.set_major_formatter(FuncFormatter("
              << "lambda value, pos: datetime.fromtimestamp(value, "
                 "timezone.utc).strftime("
              << pystr(tics.format) << ")))\n";
        } else {
            o << target << "." << axis << "axis.set_major_formatter(FormatStrFormatter("
              << pystr(tics.format) << "))\n";
        }
    } else if (tics.enabled && tics.explicit_tics.empty() && tics.format.empty() &&
               (tics.major_scale || tics.minor_scale))
        o << target << "." << axis << "axis.set_major_formatter(NullFormatter())\n";
    if (tics.rotation != 0)
        o << "plt.setp(" << target << ".get_" << axis << "ticklabels(), rotation=" << tics.rotation
          << ", ha='right')\n";
    if (tics.font_size)
        o << target << ".tick_params(axis='" << axis << "', labelsize=" << *tics.font_size << ")\n";
    if (!tics.label_color.empty())
        o << target << ".tick_params(axis='" << axis
          << "', labelcolor=" << pystr(mpl_color(tics.label_color)) << ")\n";
    if (tics.direction_explicit) {
        o << target << ".tick_params(axis='" << axis << "', direction='"
          << (tics.outward ? "out" : "in") << "')\n";
    }
    if (tics.major_scale && *tics.major_scale == 0)
        o << target << ".tick_params(axis='" << axis << "', length=0)\n";
    if (tics.label_offset) {
        const auto [dx, dy] = *tics.label_offset;
        if (is_3d) {
            // Axes3D recomputes 3D text positions and transforms on every
            // draw, so only an approximate radial label pad is available.
            // The exact independent screen-x/screen-y translation is retained
            // in the IR for future 3D rendering improvements.
            o << target << ".tick_params(axis='" << axis << "', pad="
              << "7 + (0.6 * " << dx << " + " << dy << ") * "
              << (tics.font_size ? std::to_string(*tics.font_size) : "plt.rcParams['font.size']")
              << ")\n";
        } else {
            // Gnuplot offsets label text in character cells; approximate one
            // character width as 0.6 em and height as 1 em, in screen points.
            o << "for _gp_tick_label in " << target << ".get_" << axis << "ticklabels():\n";
            o << "    _gp_size = _gp_tick_label.get_fontsize()\n";
            o << "    _gp_tick_label.set_transform(_gp_tick_label.get_transform() + "
                 "ScaledTranslation(0.6 * "
              << dx << " * _gp_size / 72, " << dy << " * _gp_size / 72, fig.dpi_scale_trans))\n";
        }
    }
}
std::string numbers(const std::vector<Point>& pts, bool x) {
    std::ostringstream o;
    o << std::setprecision(17) << '[';
    for (size_t i = 0; i < pts.size(); ++i) {
        if (i) {
            o << ',';
        }
        const double value = x ? pts[i].x : pts[i].y;
        // A missing geographic line point separates disconnected polygons.
        if (std::isfinite(value))
            o << value;
        else
            o << "float('nan')";
    }
    return o.str() + ']';
}
// Add one figure-level hover callback for point-bearing series. The generated
// Python deliberately uses only Matplotlib, without requiring mplcursors.
void emit_point_hover(std::ostringstream& o) {
    o << R"PY(
def _gp_install_hover(figure, artists):
    # Keep each callback's figure and artists local. In gretl4py, successive
    # eval_file() calls may otherwise overwrite shared Python globals.
    annotations = {}

    def _gp_on_hover(event):
        # Inspect only visible point artists in the axes under the mouse.
        # The reverse order gives the topmost (most recently plotted) series priority.
        hit = None
        if event.inaxes is not None:
            for artist in reversed(artists):
                if artist.axes is not event.inaxes or not artist.get_visible():
                    continue
                contains, details = artist.contains(event)
                if not contains:
                    continue
                indices = details.get('ind', ())
                if len(indices) == 0:
                    continue

                # scatter() stores offsets; plot(..., marker='o') stores xy data.
                scatter_artist = isinstance(artist, PathCollection)
                coords = artist.get_offsets() if scatter_artist else artist.get_xydata()
                transform = (artist.get_offset_transform() if scatter_artist
                             else artist.get_transform())
                closest = None
                distance2 = float('inf')
                for index in indices:
                    x_value, y_value = map(float, coords[index])
                    if not (math.isfinite(x_value) and math.isfinite(y_value)):
                        continue
                    pixel_x, pixel_y = transform.transform((x_value, y_value))
                    dist2 = (pixel_x - event.x)**2 + (pixel_y - event.y)**2
                    if dist2 < distance2:
                        closest = (x_value, y_value)
                        distance2 = dist2
                if closest is None:
                    continue

                if not scatter_artist:
                    # Line2D.contains() also accepts positions along line segments.
                    # Show the tooltip only close to an actual marker.
                    radius = max(4.0, artist.get_markersize() / 2 + 2.0) * figure.dpi / 72.0
                    if distance2 > radius**2:
                        continue
                hit = (artist.axes, closest)
                break

        changed = False
        for annotation_ax, annotation in annotations.items():
            if annotation.get_visible() and (hit is None or annotation_ax is not hit[0]):
                annotation.set_visible(False)
                changed = True

        if hit is not None:
            annotation_ax, (x_value, y_value) = hit
            annotation = annotations.get(annotation_ax)
            if annotation is None:
                annotation = annotation_ax.annotate(
                    '', xy=(0, 0), xytext=(10, 10), textcoords='offset points',
                    bbox=dict(boxstyle='round,pad=0.25', fc='white',
                              ec='gray', alpha=0.95),
                    fontsize=9, zorder=10)
                annotation.set_visible(False)
                annotations[annotation_ax] = annotation
            label = f'{x_value:.2f}, {y_value:.2f}'
            if (not annotation.get_visible() or annotation.xy != (x_value, y_value)
                    or annotation.get_text() != label):
                annotation.xy = (x_value, y_value)
                annotation.set_text(label)
                annotation.set_visible(True)
                changed = True

        if changed:
            figure.canvas.draw_idle()

    figure.canvas.mpl_connect('motion_notify_event', _gp_on_hover)
    return annotations

_gp_hover_annotations = _gp_install_hover(fig, _gp_hover_artists)
)PY";
}
} // namespace
std::string MatplotlibBackend::generate(const Document& d) const {
    if (d.plots.empty()) {
        throw std::runtime_error("no plots");
    }
    // Position explicit palette colorboxes only after tight_layout has adjusted
    // regular panels. Matplotlib otherwise warns about manually inserted axes.
    const bool positioned_colorboxes =
        std::any_of(d.plots.begin(), d.plots.end(), [](const Plot& p) {
            return p.colorbox && p.colorbox_position.has_value();
        });
    // Apply explicit gnuplot margins only after automatic Matplotlib layout.
    const bool manual_margins = std::any_of(d.plots.begin(), d.plots.end(), [](const Plot& p) {
        return std::any_of(
            p.margins.begin(), p.margins.end(), [](const auto& m) { return m.has_value(); });
    });
    // Register hover handling only when the plot contains visible point markers.
    // Lines and synthetic reference curves must not trigger a tooltip.
    const bool hover_points = std::any_of(d.plots.begin(), d.plots.end(), [](const Plot& p) {
        return std::any_of(p.series.begin(), p.series.end(), [](const Series& s) {
            return !s.constant_y && !s.analytic_y &&
                   (s.style == Style::Points || s.style == Style::LinesPoints);
        });
    });
    std::ostringstream o;
    if (!backend_name_.empty()) {
        // Select the requested backend before importing pyplot.
        // This affects the generated script, not the translator process.
#ifdef _WIN32
        if (backend_name_ == "QtAgg") {
            // Force PySide6 on Windows to ensure consistent Qt object lifetime.
            o << "from PySide6 import QtCore\n";
        }
#endif
        // On other platforms, Matplotlib selects the available Qt binding.
        o << "import matplotlib\n";
        o << "matplotlib.use(" << pystr(backend_name_) << ")\n";
    }
    o << "import matplotlib.pyplot as plt\n";
    o << "from matplotlib.transforms import ScaledTranslation\n";
    o << "from matplotlib.ticker import MultipleLocator, FixedLocator, "
         "FormatStrFormatter, NullFormatter, "
         "AutoMinorLocator\n";
    o << "from matplotlib.colors import LinearSegmentedColormap, Normalize\n";
    // Map-view palette lines use a collection with a color for each segment.
    if (std::any_of(
            d.plots.begin(), d.plots.end(), [](const Plot& p) { return !p.palette_xy.empty(); }))
        o << "from matplotlib.collections import LineCollection\n";
    // NumPy is needed for gridded plots and palette-colored trajectories.
    if (std::any_of(d.plots.begin(), d.plots.end(), [](const Plot& p) {
            return !p.contours.empty() || !p.surfaces.empty() || !p.palette_xy.empty();
        }))
        o << "import numpy as np\n";
    o << "from matplotlib.ticker import FuncFormatter\n";
    o << "from datetime import datetime, timezone\n";
    if (hover_points) {
        // A single registry serves all panels and secondary axes in the figure.
        o << "import math\nfrom matplotlib.collections import PathCollection\n";
        o << "_gp_hover_artists = []\n";
    }
    if (d.positioned_multiplot) {
        // Explicit gnuplot geometry is expressed as fractions of the figure.
        o << "fig = plt.figure(figsize=(" << figure_size(d) << "), dpi=100)\n";
    } else {
        o << "fig, axes = plt.subplots(" << (d.multiplot ? d.rows : 1) << ", "
          << (d.multiplot ? d.cols : 1) << ", squeeze=False, figsize=(" << figure_size(d)
          << "), dpi=100)\n";
        o << "axes = axes.flatten()\n";
        if (d.plots.size() >
            static_cast<size_t>((d.multiplot ? d.rows : 1) * (d.multiplot ? d.cols : 1))) {
            throw std::runtime_error("more plots than multiplot cells");
        }
    }
    // A multiplot title is a figure-level heading, not the first panel's title.
    if (!d.multiplot_title.empty())
        o << "fig.suptitle(" << pystr(d.multiplot_title) << ")\n";
    if (positioned_colorboxes)
        o << "_gp_manual_colorbars = []\n";
    if (manual_margins)
        o << "_gp_manual_margins = []\n";
    for (size_t j = 0; j < d.plots.size(); ++j) {
        const auto& p = d.plots[j];
        if (d.positioned_multiplot) {
            // A gnuplot panel's size and origin describe its layout region, not
            // the axes rectangle. Reserve space inside each region for tick labels,
            // axis titles and the plot title so adjacent panels do not overlap.
            // The outer margins also keep annotations away from the figure edges.
            constexpr double outer_left = 0.04;
            constexpr double outer_bottom = 0.04;
            constexpr double outer_width = 0.92;
            constexpr double outer_height = 0.92;
            constexpr double inset_left = 0.10;
            constexpr double inset_bottom = 0.09;
            constexpr double inset_width = 0.82;
            constexpr double inset_height = 0.78;
            const double left = outer_left + outer_width * (p.origin_x + inset_left * p.size_x);
            const double bottom =
                outer_bottom + outer_height * (p.origin_y + inset_bottom * p.size_y);
            const double width = outer_width * inset_width * p.size_x;
            const double height = outer_height * inset_height * p.size_y;
            o << "ax = fig.add_axes([" << left << "," << bottom << "," << width << "," << height
              << "]" << (!p.surfaces.empty() ? ", projection='3d'" : "") << ")\n";
        } else {
            // A skipped gridplot cell has no Plot, so use its explicit index.
            const auto cells =
                static_cast<size_t>((d.multiplot ? d.rows : 1) * (d.multiplot ? d.cols : 1));
            if (p.panel_index >= cells)
                throw std::runtime_error("more plots than multiplot cells");
            o << "ax = axes[" << p.panel_index << "]\n";
            if (!p.surfaces.empty()) {
                // Replace only this panel with a 3D axis; 2D panels remain intact.
                o << "ax.remove()\n";
                o << "ax = fig.add_subplot(" << (d.multiplot ? d.rows : 1) << ", "
                  << (d.multiplot ? d.cols : 1) << ", " << (p.panel_index + 1)
                  << ", projection='3d')\n";
                o << "axes[" << p.panel_index << "] = ax\n";
            }
        }
        if (manual_margins && std::any_of(p.margins.begin(), p.margins.end(), [](const auto& m) {
                return m.has_value();
            })) {
            // Character-unit margins are relative to the panel's outer region;
            // screen coordinates are always absolute figure fractions.
            double region_left, region_bottom, region_width, region_height;
            if (d.positioned_multiplot) {
                region_left = 0.04 + 0.92 * p.origin_x;
                region_bottom = 0.04 + 0.92 * p.origin_y;
                region_width = 0.92 * p.size_x;
                region_height = 0.92 * p.size_y;
            } else {
                const int cols = d.multiplot ? d.cols : 1;
                const int rows = d.multiplot ? d.rows : 1;
                region_left = static_cast<double>(p.panel_index % cols) / cols;
                region_bottom = 1.0 - static_cast<double>(p.panel_index / cols + 1) / rows;
                region_width = 1.0 / cols;
                region_height = 1.0 / rows;
            }
            o << "_gp_manual_margins.append((ax, (";
            for (size_t side = 0; side < p.margins.size(); ++side) {
                if (side)
                    o << ", ";
                if (p.margins[side])
                    o << "(" << p.margins[side]->value << ", "
                      << (p.margins[side]->at_screen ? "True" : "False") << ")";
                else
                    o << "None";
            }
            o << "), (" << region_left << ", " << region_bottom << ", " << region_width << ", "
              << region_height << ")))\n";
        }
        bool twin = false;
        // Gnuplot matrix coordinates start at (0, 0) in the bottom-left.
        // Nearest-neighbor interpolation preserves individual matrix cells.
        // A defined palette is normalized over its own breakpoint domain.
        // Color-axis limits are applied independently to the image normalization.
        if (!p.colors.stops.empty()) {
            const auto& stops = p.colors.stops;
            const double low = stops.front().value, high = stops.back().value;
            // A palette whose stops all share a position has no range to
            // normalize. Use its final color as a constant colormap.
            const bool constant_palette = low == high;
            const size_t count = constant_palette ? 2 : stops.size();
            o << "cmap = LinearSegmentedColormap.from_list('gnuplot_palette', [";
            o << std::setprecision(17);
            for (size_t k = 0; k < count; ++k) {
                if (k) {
                    o << ", ";
                }
                const auto& stop = constant_palette ? stops.back() : stops[k];
                const double position =
                    constant_palette ? static_cast<double>(k) : (stop.value - low) / (high - low);
                o << "(" << position << ", ";
                if (stop.rgb) {
                    const auto& rgb = *stop.rgb;
                    o << "(" << rgb[0] << ", " << rgb[1] << ", " << rgb[2] << ")";
                } else {
                    o << pystr(mpl_color(stop.color));
                }
                o << ")";
            }
            o << "])\n";
        }
        if (p.colors.negative) {
            // Reversal changes the lookup order; cbrange and data stay intact.
            o << (p.colors.stops.empty() ? "cmap = plt.get_cmap('viridis').reversed()\n"
                                         : "cmap = cmap.reversed()\n");
        }
        if (!p.surfaces.empty()) {
            // Grid indices become Gnuplot matrix coordinates; color encodes Z.
            // Explicit XYZ sources instead retain their original coordinates.
            // This branch deliberately avoids all 2D-specific axis formatting.
            for (const auto& surface : p.surfaces) {
                if (surface.xyz_points.empty()) {
                    // Matrix pseudo-columns are coordinates of the rectangular grid.
                    o << "_gp_surface_z = np.asarray(" << matrix_numbers(surface.matrix)
                      << ", dtype=float)\n";
                    o << "_gp_surface_y, _gp_surface_x = np.indices(_gp_surface_z.shape)\n";
                } else {
                    // Named non-matrix data use their explicit X, Y and Z values.
                    o << "_gp_xyz = np.asarray([";
                    o << std::setprecision(17);
                    for (size_t k = 0; k < surface.xyz_points.size(); ++k) {
                        if (k)
                            o << ", ";
                        const auto& xyz = surface.xyz_points[k];
                        o << "[" << xyz[0] << ", " << xyz[1] << ", " << xyz[2] << "]";
                    }
                    o << "], dtype=float)\n";
                    if (surface.dgrid3d) {
                        const auto [nx, ny, qnorm] = *surface.dgrid3d;
                        // Recreate Gnuplot's qnorm inverse-distance weighted
                        // dgrid3d surface; exact hits use the source point.
                        o << "_gp_surface_x, _gp_surface_y = np.meshgrid("
                             "np.linspace(_gp_xyz[:,0].min(), _gp_xyz[:,0].max(), "
                          << nx
                          << "), np.linspace(_gp_xyz[:,1].min(), "
                             "_gp_xyz[:,1].max(), "
                          << ny << "))\n";
                        o << "_gp_dx = np.abs(_gp_surface_x[...,None] - _gp_xyz[:,0])\n";
                        o << "_gp_dy = np.abs(_gp_surface_y[...,None] - _gp_xyz[:,1])\n";
                        o << "_gp_dist = _gp_dx**" << qnorm << " + _gp_dy**" << qnorm << "\n";
                        o << "_gp_weights = np.divide(1., _gp_dist, "
                             "out=np.zeros_like(_gp_dist), where=_gp_dist>0)\n";
                        o << "_gp_den = _gp_weights.sum(axis=2)\n";
                        o << "_gp_surface_z = np.divide("
                             "np.sum(_gp_weights * _gp_xyz[:,2], axis=2), _gp_den, "
                             "out=np.full(_gp_den.shape, np.nan), where=_gp_den>0)\n";
                        o << "_gp_exact = (_gp_dist == 0)\n";
                        o << "_gp_surface_z = np.where(_gp_exact.any(axis=2), "
                             "_gp_xyz[:,2][np.argmax(_gp_exact, axis=2)], _gp_surface_z)\n";
                    }
                }
                if (!surface.xyz_points.empty() && !surface.dgrid3d) {
                    // Un-gridded XYZ points are approximated by triangular faces.
                    o << "_gp_surface = ax.plot_trisurf(_gp_xyz[:,0], _gp_xyz[:,1], "
                         "_gp_xyz[:,2], linewidth=0, antialiased=True, cmap="
                      << (p.colors.stops.empty() && !p.colors.negative ? "'viridis'" : "cmap");
                } else {
                    o << "_gp_surface = ax.plot_surface(_gp_surface_x, _gp_surface_y, "
                         "_gp_surface_z, linewidth=0, antialiased=True, cmap="
                      << (p.colors.stops.empty() && !p.colors.negative ? "'viridis'" : "cmap");
                }
                if (p.colors.min || p.colors.max) {
                    o << ", norm=Normalize(vmin="
                      << (p.colors.min ? std::to_string(*p.colors.min) : "None")
                      << ", vmax=" << (p.colors.max ? std::to_string(*p.colors.max) : "None")
                      << ")";
                }
                o << ")\n";
                if (p.colorbox) {
                    if (p.colorbox_position) {
                        // Defer figure-relative geometry until after tight_layout.
                        const auto& rect = *p.colorbox_position;
                        o << "_gp_manual_colorbars.append((_gp_surface, (" << rect[0] << ", "
                          << rect[1] << ", " << rect[2] << ", " << rect[3] << "), "
                          << pystr(p.colors.label) << "))\n";
                    } else {
                        o << "_gp_colorbar = fig.colorbar(_gp_surface, ax=ax, shrink=0.65)\n";
                        if (!p.colors.label.empty())
                            o << "_gp_colorbar.set_label(" << pystr(p.colors.label) << ")\n";
                    }
                }
            }
            o << "ax.set_title(" << pystr(p.title) << ")\n";
            o << "ax.set_xlabel(" << pystr(p.x.label) << ")\n";
            o << "ax.set_ylabel(" << pystr(p.y.label) << ")\n";
            o << "ax.set_zlabel(" << pystr(p.z.label);
            if (p.z.label_font_size)
                o << ", fontsize=" << *p.z.label_font_size;
            if (p.z.label_rotation)
                o << ", rotation=" << *p.z.label_rotation;
            o << ")\n";
            if (p.z.label_rotation)
                o << "ax.zaxis.set_rotate_label(False)\n";
            // Approximate Gnuplot's view rotation in Matplotlib's azimuth frame.
            o << "ax.view_init(elev=" << p.view_elevation.value_or(30.0)
              << ", azim=" << (p.view_azimuth.value_or(60.0) - 90.0) << ")\n";
            if (p.x.min)
                o << "ax.set_xlim(left=" << *p.x.min << ")\n";
            if (p.x.max)
                o << "ax.set_xlim(right=" << *p.x.max << ")\n";
            if (p.y.min)
                o << "ax.set_ylim(bottom=" << *p.y.min << ")\n";
            if (p.y.max)
                o << "ax.set_ylim(top=" << *p.y.max << ")\n";
            if (p.z.min)
                o << "ax.set_zlim(bottom=" << *p.z.min << ")\n";
            if (p.z.max)
                o << "ax.set_zlim(top=" << *p.z.max << ")\n";
            // Surface plots also need the global/axis-specific tic settings.
            // Labels are translated approximately because Axes3D overrides
            // their display transforms during rendering.
            emit_tics(o, p.x.tics, "x", "ax", false, true);
            emit_tics(o, p.y.tics, "y", "ax", false, true);
            emit_tics(o, p.z.tics, "z", "ax", false, true);
            if (p.ztics_disabled)
                o << "ax.set_zticks([])\n";
            continue;
        }
        for (const auto& image : p.images) {
            o << "ax.imshow(" << matrix_numbers(image)
              << ", origin='lower', interpolation='nearest', aspect='auto'";
            if (!p.colors.stops.empty() || p.colors.negative) {
                o << ", cmap=cmap";
            }
            if (p.colors.min || p.colors.max) {
                // A missing bound uses the observed image range, as with autoscaling.
                o << ", norm=Normalize(";
                o << "vmin=" << (p.colors.min ? std::to_string(*p.colors.min) : "None");
                o << ", vmax=" << (p.colors.max ? std::to_string(*p.colors.max) : "None") << ")";
            }
            o << ")\n";
            // Colorboxes are optional; the most recently rendered image owns the
            // scale.
            if (p.colorbox) {
                if (p.colorbox_position) {
                    // Explicit colorbox placement is relative to the whole figure.
                    const auto& rect = *p.colorbox_position;
                    o << "_gp_manual_colorbars.append((ax.images[-1], (" << rect[0] << ", "
                      << rect[1] << ", " << rect[2] << ", " << rect[3] << "), "
                      << pystr(p.colors.label) << "))\n";
                } else {
                    o << "_gp_colorbar = fig.colorbar(ax.images[-1], ax=ax)\n";
                    if (!p.colors.label.empty())
                        o << "_gp_colorbar.set_label(" << pystr(p.colors.label) << ")\n";
                }
            }
        }
        // Geoplot's indexed filledcurves represent map polygons. Use patches,
        // not fill_between(), which instead represents confidence bands.
        if (!p.polygons.empty()) {
            double minimum = p.polygons.front().palette_value;
            double maximum = minimum;
            for (const auto& polygon : p.polygons) {
                minimum = std::min(minimum, polygon.palette_value);
                maximum = std::max(maximum, polygon.palette_value);
            }
            o << "from matplotlib.patches import Polygon as _gp_Polygon\n";
            o << "from matplotlib.cm import ScalarMappable as _gp_ScalarMappable\n";
            o << "_gp_map_cmap = "
              << (p.colors.stops.empty() && !p.colors.negative ? "plt.get_cmap('viridis')" : "cmap")
              << "\n";
            o << "_gp_map_norm = Normalize(vmin=" << std::setprecision(17)
              << p.colors.min.value_or(minimum) << ", vmax=" << p.colors.max.value_or(maximum)
              << ")\n";
            for (const auto& polygon : p.polygons) {
                // Keep disconnected rings distinct, even when they share one
                // color-axis value (e.g. islands of the same state).
                for (const auto& ring : polygon.rings) {
                    o << "ax.add_patch(_gp_Polygon([";
                    for (size_t vertex = 0; vertex < ring.size(); ++vertex) {
                        if (vertex)
                            o << ", ";
                        o << "(" << ring[vertex].x << ", " << ring[vertex].y << ")";
                    }
                    o << "], closed=True, facecolor=_gp_map_cmap(_gp_map_norm("
                      << polygon.palette_value << ")), edgecolor='none', linewidth=0, zorder=1))\n";
                }
            }
            o << "ax.autoscale_view()\n";
            if (p.colorbox) {
                o << "_gp_map_mappable = _gp_ScalarMappable(norm=_gp_map_norm, "
                     "cmap=_gp_map_cmap)\n";
                if (p.colorbox_position) {
                    const auto& rect = *p.colorbox_position;
                    o << "_gp_manual_colorbars.append((_gp_map_mappable, (" << rect[0] << ", "
                      << rect[1] << ", " << rect[2] << ", " << rect[3] << "), "
                      << pystr(p.colors.label) << "))\n";
                } else {
                    o << "_gp_colorbar = fig.colorbar(_gp_map_mappable, ax=ax)\n";
                    if (!p.colors.label.empty())
                        o << "_gp_colorbar.set_label(" << pystr(p.colors.label) << ")\n";
                }
            }
        }
        // A map-view XYZ splot projects to XY, with time (or another third
        // column) determining each marker color or line-segment color.
        for (const auto& palette_plot : p.palette_xy) {
            o << "_gp_palette_xyz = np.asarray([";
            o << std::setprecision(17);
            for (size_t k = 0; k < palette_plot.points.size(); ++k) {
                if (k)
                    o << ", ";
                const auto& point = palette_plot.points[k];
                o << "[" << point[0] << ", " << point[1] << ", " << point[2] << "]";
            }
            o << "], dtype=float)\n";
            // Automatic cbrange spans point values, not just line-segment
            // midpoints; both line and marker artists share this norm.
            o << "_gp_palette_norm = Normalize(vmin="
              << (p.colors.min ? std::to_string(*p.colors.min)
                               : "float(np.min(_gp_palette_xyz[:,2]))")
              << ", vmax="
              << (p.colors.max ? std::to_string(*p.colors.max)
                               : "float(np.max(_gp_palette_xyz[:,2]))")
              << ")\n";
            const std::string cmap_source =
                (p.colors.stops.empty() && !p.colors.negative) ? "'viridis'" : "cmap";
            if (palette_plot.style != Style::Points) {
                // Segment midpoints approximate gnuplot's palette-interpolated
                // line colors without changing their original XY coordinates.
                o << "_gp_palette_segments = np.stack(("
                     "_gp_palette_xyz[:-1,:2], _gp_palette_xyz[1:,:2]), axis=1)\n";
                o << "_gp_palette_values = (_gp_palette_xyz[:-1,2] + "
                     "_gp_palette_xyz[1:,2]) / 2\n";
                o << "_gp_palette_artist = LineCollection(_gp_palette_segments, "
                     "cmap="
                  << cmap_source << ", norm=_gp_palette_norm, linewidths=" << palette_plot.width
                  << ")\n";
                o << "_gp_palette_artist.set_array(_gp_palette_values)\n";
                o << "ax.add_collection(_gp_palette_artist)\n";
            }
            if (palette_plot.style != Style::Lines) {
                o << "_gp_palette_artist = ax.scatter(_gp_palette_xyz[:,0], "
                     "_gp_palette_xyz[:,1], c=_gp_palette_xyz[:,2], cmap="
                  << cmap_source << ", norm=_gp_palette_norm, zorder=4)\n";
            }
            o << "ax.autoscale_view()\n";
            if (p.colorbox) {
                if (p.colorbox_position) {
                    const auto& rect = *p.colorbox_position;
                    o << "_gp_manual_colorbars.append((_gp_palette_artist, (" << rect[0] << ", "
                      << rect[1] << ", " << rect[2] << ", " << rect[3] << "), "
                      << pystr(p.colors.label) << "))\n";
                } else {
                    o << "_gp_colorbar = fig.colorbar(_gp_palette_artist, ax=ax)\n";
                    if (!p.colors.label.empty())
                        o << "_gp_colorbar.set_label(" << pystr(p.colors.label) << ")\n";
                }
            }
        }
        // A flat `splot ... matrix with lines` is a 2D contour map, not a
        // projected 3D surface. Matrix row and column indices are gnuplot's
        // XY coordinates. Matplotlib computes the level curves from the grid.
        for (const auto& contour : p.contours) {
            if (!contour.xyz_points.empty()) {
                // Gnuplot's dgrid3d interpolates the XYZ samples in data-space.
                // Preserve actual x/y coordinates rather than matrix indices.
                const auto [nx, ny, norm] = *contour.dgrid3d;
                o << "_gp_xyz = np.asarray([";
                o << std::setprecision(17);
                for (size_t k = 0; k < contour.xyz_points.size(); ++k) {
                    if (k)
                        o << ", ";
                    const auto& xyz = contour.xyz_points[k];
                    o << "[" << xyz[0] << ", " << xyz[1] << ", " << xyz[2] << "]";
                }
                o << "], dtype=float)\n";
                o << "_gp_map_x, _gp_map_y = np.meshgrid(np.linspace(_gp_xyz[:,0].min(), "
                     "_gp_xyz[:,0].max(), "
                  << nx
                  << "), np.linspace(_gp_xyz[:,1].min(), "
                     "_gp_xyz[:,1].max(), "
                  << ny << "))\n";
                o << "_gp_dx = np.abs(_gp_map_x[...,None] - _gp_xyz[:,0])\n";
                o << "_gp_dy = np.abs(_gp_map_y[...,None] - _gp_xyz[:,1])\n";
                o << "_gp_dist = _gp_dx**" << norm << " + _gp_dy**" << norm << "\n";
                o << "_gp_weights = np.divide(1., _gp_dist, out=np.zeros_like(_gp_dist), "
                     "where=_gp_dist>0)\n";
                o << "_gp_den = _gp_weights.sum(axis=2)\n";
                o << "_gp_contour_values = np.divide("
                     "np.sum(_gp_weights * _gp_xyz[:,2], axis=2), _gp_den, "
                     "out=np.full(_gp_den.shape, np.nan), where=_gp_den>0)\n";
                o << "_gp_exact = (_gp_dist == 0)\n";
                o << "_gp_contour_values = np.where(_gp_exact.any(axis=2), "
                     "_gp_xyz[:,2][np.argmax(_gp_exact, axis=2)], _gp_contour_values)\n";
            } else {
                o << "_gp_contour_values = " << matrix_numbers(contour.matrix) << "\n";
            }
            if (contour.filled_map) {
                o << "_gp_map = ax.pcolormesh(_gp_map_x, _gp_map_y, "
                     "_gp_contour_values, shading='auto', cmap="
                  << (p.colors.stops.empty() && !p.colors.negative ? "'viridis'" : "cmap");
                if (p.colors.min || p.colors.max) {
                    o << ", norm=Normalize(vmin="
                      << (p.colors.min ? std::to_string(*p.colors.min) : "None")
                      << ", vmax=" << (p.colors.max ? std::to_string(*p.colors.max) : "None")
                      << ")";
                }
                o << ")\n";
                if (p.colorbox) {
                    if (p.colorbox_position) {
                        const auto& rect = *p.colorbox_position;
                        o << "_gp_manual_colorbars.append((_gp_map, (" << rect[0] << ", " << rect[1]
                          << ", " << rect[2] << ", " << rect[3] << "), " << pystr(p.colors.label)
                          << "))\n";
                    } else {
                        o << "_gp_colorbar = fig.colorbar(_gp_map, ax=ax)\n";
                    }
                }
                continue;
            }
            o << "_gp_contour_kwargs = {}\n";
            if (!contour.colors.empty() && contour.levels.empty()) {
                // Use fixed interior levels when a named linetype palette must
                // be assigned one-to-one to the requested number of contours.
                o << "_gp_contour_z = np.asarray(_gp_contour_values, dtype=float)\n";
                o << "_gp_contour_low = float(np.nanmin(_gp_contour_z))\n";
                o << "_gp_contour_high = float(np.nanmax(_gp_contour_z))\n";
                o << "_gp_contour_levels = np.linspace(_gp_contour_low, _gp_contour_high, "
                  << (contour.level_count + 2) << ")[1:-1]\n";
            } else if (contour.levels.empty()) {
                o << "_gp_contour_levels = " << contour.level_count << "\n";
            } else {
                o << "_gp_contour_levels = [";
                for (size_t i = 0; i < contour.levels.size(); ++i) {
                    if (i)
                        o << ", ";
                    o << std::setprecision(17) << contour.levels[i];
                }
                o << "]\n";
            }
            if (!contour.colors.empty()) {
                o << "_gp_contour_kwargs['colors'] = [";
                for (size_t i = 0; i < contour.colors.size(); ++i) {
                    if (i)
                        o << ", ";
                    o << pystr(mpl_color(contour.colors[i]));
                }
                o << "]\n";
            }
            if (!contour.widths.empty()) {
                o << "_gp_contour_kwargs['linewidths'] = [";
                for (size_t i = 0; i < contour.widths.size(); ++i) {
                    if (i)
                        o << ", ";
                    o << std::setprecision(17) << contour.widths[i];
                }
                o << "]\n";
            }
            if (!contour.xyz_points.empty()) {
                o << "_gp_contour = ax.contour(_gp_map_x, _gp_map_y, "
                     "_gp_contour_values, levels=_gp_contour_levels, **_gp_contour_kwargs)\n";
            } else {
                o << "_gp_contour = ax.contour(np.arange(len(_gp_contour_values[0])), "
                     "np.arange(len(_gp_contour_values)), _gp_contour_values, "
                     "levels=_gp_contour_levels, **_gp_contour_kwargs)\n";
            }
        }
        // Place matrix labels at their gnuplot cell coordinates (column, row).
        // The numeric format and RGB condition are retained as plot data.
        // Conditional RGB styles and optional enhanced-text font sizes remain
        // independent: ordinary numeric annotations inherit Matplotlib's color.
        for (const auto& labels : p.matrix_labels) {
            o << "for row_index, values in enumerate(" << matrix_numbers(labels.matrix) << "):\n";
            o << "    for column_index, value in enumerate(values):\n";
            // Suppress missing-cell labels in triangular correlation plots.
            o << "        if value != value:\n";
            o << "            continue\n";
            if (labels.conditional_color) {
                // Normalize gnuplot colors before emitting Python color literals.
                o << "        color = " << pystr(mpl_color(labels.below_color)) << " if value "
                  << labels.threshold << " else " << pystr(mpl_color(labels.otherwise_color))
                  << "\n";
            }
            o << "        ax.text(column_index, row_index, " << pystr(labels.format) << " % value";
            if (labels.conditional_color)
                o << ", color=color";
            if (labels.font_size)
                o << ", fontsize=" << *labels.font_size;
            o << ", ha='center', va='center')\n";
        }
        // Analytic functions may precede inline data in a single gnuplot plot
        // command. Determine their x domain from all plotted data series rather
        // than from Matplotlib's initial (0, 1) axes limits.
        std::optional<double> data_x_min, data_x_max;
        for (const auto& source : p.series) {
            for (const auto& point : source.points) {
                if (!std::isfinite(point.x))
                    continue;
                data_x_min = data_x_min ? std::min(*data_x_min, point.x) : point.x;
                data_x_max = data_x_max ? std::max(*data_x_max, point.x) : point.x;
            }
        }
        // In auto-contrast mode, distinguish graphical roles in combined plots.
        // Single-series plots retain their original source colors.
        // Colors are assigned by role and occurrence, not by the source's palette.
        size_t line_index = 0, box_index = 0, other_index = 0;
        const bool contrast_plot = auto_contrast_ && p.series.size() > 1;
        // Keep error bars the same color as the preceding point-estimate line.
        std::string last_line_color;
        // Separate positive and negative stacking bases for histogram series.
        o << "_hist_positive = {}\n_hist_negative = {}\n";
        const auto histogram_count =
            std::count_if(p.series.begin(), p.series.end(), [](const Series& s) {
                return s.style == Style::Histograms;
            });
        // Each clustered histogram series has its own bar slot within each x.
        o << "_gp_hist_series = 0\n";
        for (const auto& s : p.series) {
            if (s.yaxis == 2 && !twin) {
                o << "ax2 = ax.twinx()\n";
                twin = true;
            }
            o << "target = " << (s.yaxis == 2 ? "ax2" : "ax") << "\n";
            o << "x = " << numbers(s.points, true) << "\ny = " << numbers(s.points, false) << "\n";
            if (p.polar && !s.constant_y && !s.analytic_y) {
                // Convert gnuplot theta/r data to Cartesian coordinates on the
                // ordinary Matplotlib axes (as used by libgretl's root plots).
                o << "import math\n";
                o << "x, y = ([radius * math.cos(theta) for theta, radius in zip(x, y)], "
                     "[radius * math.sin(theta) for theta, radius in zip(x, y)])\n";
            }
            o << "kw = {'label': " << (s.title.empty() ? "'_nolegend_'" : pystr(s.title)) << "}";
            // All layers of a libgretl boxplot share one color, including
            // the median and the two dotted notch boundaries.
            if (s.style == Style::Candlesticks) {
                o << "\nkw['color'] = '#E76F00'";
            } else if ((s.style == Style::ErrorBars || s.style == Style::XErrorBars) &&
                       !s.explicit_color && !last_line_color.empty()) {
                // libgretl emits each IRF line immediately before its error bars.
                o << "\nkw['color'] = " << pystr(last_line_color);
            } else if (contrast_plot && !s.explicit_color && s.style != Style::FilledCurve) {
                // Each role has its own palette; repeated series cycle through distinct
                // hues.
                static const char* box_colors[] = {"#B8C5D5", "#86A7C1", "#D6B68C", "#A8BFA3"};
                static const char* line_colors[] = {"#C05A35", "#238477", "#694FA3", "#A34172"};
                static const char* other_colors[] = {"#238477", "#694FA3", "#C05A35", "#A34172"};
                const char* color;
                if (s.style == Style::Boxes) {
                    color = box_colors[(box_index++) % 4];
                } else if (s.style == Style::Lines || s.style == Style::LinesPoints ||
                           s.style == Style::Steps)
                    color = line_colors[(line_index++) % 4];
                else
                    color = other_colors[(other_index++) % 4];
                o << "\nkw['color'] = " << pystr(color);
                if (s.style == Style::Lines)
                    last_line_color = color;
            } else if (!s.color.empty()) {
                const auto color = mpl_color(s.color);
                o << "\nkw['color'] = " << pystr(color);
                if (s.style == Style::Lines)
                    last_line_color = color;
            }
            o << "\nkw['linewidth'] = " << s.width << "\n";
            // Translate the gnuplot dash type into a matplotlib line style.
            if (s.dash_type == 2) {
                o << "kw['linestyle'] = '--'\n";
            } else if (s.dash_type == 3) {
                // Gnuplot's line type 0 uses a dotted reference line.
                o << "kw['linestyle'] = ':'\n";
            } else if (s.dash_type == 4) {
                // The fourth numeric pattern alternates dashes and dots.
                o << "kw['linestyle'] = '-.'\n";
            } else if (s.dash_type == 5) {
                // Retain the fifth pattern's two dots between long dashes.
                o << "kw['linestyle'] = (0, (6, 2, 1, 2, 1, 2))\n";
            }
            // Palette coordinates for financial candles and volume bars are
            // independent of their ordinary style/line type colors.
            if (!s.palette_values.empty()) {
                o << "_gp_palette_values = [";
                for (size_t k = 0; k < s.palette_values.size(); ++k) {
                    if (k)
                        o << ", ";
                    o << std::setprecision(17) << s.palette_values[k];
                }
                o << "]\n";
                if (p.colors.stops.empty() && !p.colors.negative)
                    o << "_gp_candle_cmap = plt.get_cmap('viridis')\n";
                else
                    o << "_gp_candle_cmap = cmap\n";
                o << "_gp_candle_norm = Normalize(vmin="
                  << (p.colors.min ? std::to_string(*p.colors.min) : "min(_gp_palette_values)")
                  << ", vmax="
                  << (p.colors.max ? std::to_string(*p.colors.max) : "max(_gp_palette_values)")
                  << ")\n";
                o << "_gp_palette_colors = [_gp_candle_cmap(_gp_candle_norm(z)) for z in "
                     "_gp_palette_values]\n";
            }
            if (s.analytic_y) {
                // The analytic-function translator currently uses Cartesian x.
                // Never silently misrepresent a polar function as y = f(x).
                if (p.polar)
                    throw std::runtime_error("polar analytic functions are not supported");
                // Sample the validated function over the explicit x range, or
                // over the full data x range when functions precede data series.
                // math functions are evaluated pointwise; invalid domain points become
                // NaN.
                if (s.style != Style::Lines) {
                    throw std::runtime_error("unsupported analytic function style");
                }
                o << "x_min, x_max = ";
                if (p.x.min) {
                    o << std::setprecision(17) << *p.x.min;
                } else if (data_x_min) {
                    o << std::setprecision(17) << *data_x_min;
                } else {
                    o << "ax.get_xlim()[0]";
                }
                o << ", ";
                if (p.x.max) {
                    o << std::setprecision(17) << *p.x.max;
                } else if (data_x_max) {
                    o << std::setprecision(17) << *data_x_max;
                } else {
                    o << "ax.get_xlim()[1]";
                }
                o << "\n";
                o << "x = [x_min + (x_max - x_min)*i/199 for i in range(200)]\n";
                o << "import math\n";
                o << "def _gp_fit(value):\n";
                o << "    try: return " << *s.analytic_y << "\n";
                o << "    except (ValueError, ZeroDivisionError, OverflowError): "
                     "return "
                     "float('nan')\n";
                o << "y = [_gp_fit(value) for value in x]\n";
                o << "target.plot(x, y, zorder=3, **kw)\n";
                continue;
            }
            if (s.constant_y) {
                // A constant gnuplot function spans the current axes independently of x
                // data. axhline uses axis-relative horizontal coordinates and preserves
                // line styles.
                if (s.style != Style::Lines) {
                    throw std::runtime_error("unsupported constant function style");
                }
                if (p.polar) {
                    // In polar mode `plot 1` means r=1: a unit circle, not
                    // a horizontal line. Closing the sampled curve avoids a gap.
                    o << "import math\n";
                    o << "_gp_angles = [2 * math.pi * i / 360 for i in range(361)]\n";
                    o << "target.plot([" << std::setprecision(17) << *s.constant_y
                      << " * math.cos(theta) for theta in _gp_angles], [" << *s.constant_y
                      << " * math.sin(theta) for theta in _gp_angles], zorder=3, **kw)\n";
                } else {
                    o << "target.axhline(" << std::setprecision(17) << *s.constant_y << ", **kw)\n";
                }
                continue;
            }
            switch (s.style) {
                case Style::Candlesticks: {
                    // Draw the gnuplot five-column candlestick geometry directly.
                    // Equal open/close values produce horizontal whisker caps.
                    o << "_low = [";
                    for (size_t j = 0; j < s.candle_low.size(); ++j) {
                        if (j)
                            o << ", ";
                        o << std::setprecision(17) << s.candle_low[j];
                    }
                    o << "]\n_high = [";
                    for (size_t j = 0; j < s.candle_high.size(); ++j) {
                        if (j)
                            o << ", ";
                        o << std::setprecision(17) << s.candle_high[j];
                    }
                    o << "]\n_top = [";
                    for (size_t j = 0; j < s.candle_top.size(); ++j) {
                        if (j)
                            o << ", ";
                        o << std::setprecision(17) << s.candle_top[j];
                    }
                    o << "]\n";
                    o << "_cw = " << (p.box_width ? *p.box_width : 0.5) << "\n";
                    // Gnuplot lt 0 is used for dotted notch bounds in libgretl.
                    o << "_cstyle = " << (s.line_type == 0 ? "':'" : "'-'") << "\n";
                    o << "_gp_candle_colors = "
                      << (s.palette_values.empty() ? "[kw.get('color', 'black')] * len(x)"
                                                   : "_gp_palette_colors")
                      << "\n";
                    o << "for _cx, _a, _lo, _hi, _b, _cc in zip(x, y, _low, _high, _top, "
                         "_gp_candle_colors):\n";
                    o << "    target.vlines(_cx, _lo, _hi, color=_cc, "
                         "linewidth=kw['linewidth'], linestyles=_cstyle)\n";
                    o << "    if _a == _b:\n";
                    o << "        target.hlines(_a, _cx-_cw/2, _cx+_cw/2, "
                         "color=_cc, linewidth=kw['linewidth'], linestyles=_cstyle)\n";
                    o << "    else:\n";
                    o << "        from matplotlib.patches import Rectangle\n";
                    o << "        target.add_patch(Rectangle((_cx-_cw/2, min(_a,_b)), _cw, "
                         "abs(_b-_a), fill=True, facecolor=_cc, edgecolor=kw.get('color', "
                         "'black'), "
                         "linewidth=kw['linewidth'], linestyle=_cstyle))\n";
                    break;
                }
                case Style::FilledCurve:
                    // A three-column filledcurve defines lower and upper boundaries.
                    o << "upper = [";
                    for (size_t j = 0; j < s.upper.size(); ++j) {
                        if (j)
                            o << ", ";
                        o << std::setprecision(17) << s.upper[j];
                    }
                    o << "]\n";
                    o << "kw.pop('linewidth', None)\n";
                    // Apply the global gnuplot fill density to confidence bands.
                    o << "target.fill_between(x, y, upper, alpha="
                      << p.fill_alpha * s.color_alpha.value_or(1.0)
                      << ", linewidth=0, zorder=0, **kw)\n";
                    break;
                case Style::ErrorBars:
                case Style::XErrorBars: {
                    // Matplotlib requires nonnegative errors relative to the central
                    // value. Asymmetric confidence intervals can exclude the
                    // point estimate, so use their midpoint for the whiskers and
                    // draw the actual estimate as a separate point marker.
                    o << "lower = [";
                    for (size_t j = 0; j < s.lower.size(); ++j) {
                        if (j)
                            o << ", ";
                        o << std::setprecision(17) << s.lower[j];
                    }
                    o << "]\nupper = [";
                    for (size_t j = 0; j < s.upper.size(); ++j) {
                        if (j)
                            o << ", ";
                        o << std::setprecision(17) << s.upper[j];
                    }
                    o << "]\n";
                    o << "_mid = [(lo + hi) / 2 for lo, hi in zip(lower, upper)]\n";
                    if (s.style == Style::XErrorBars) {
                        // Horizontal whiskers are centered at interval midpoints;
                        // their y positions remain those of the estimates.
                        o << "_xerr = [[mid - lo for mid, lo in zip(_mid, lower)], "
                             "[hi - mid for mid, hi in zip(_mid, upper)]]\n";
                        o << "target.errorbar(_mid, y, xerr=_xerr, fmt='none', "
                             "ecolor=kw.get('color', 'C0'), elinewidth=kw['linewidth'], "
                             "capsize=2, label=kw['label'], zorder=2)\n";
                    } else {
                        o << "_yerr = [[mid - lo for mid, lo in zip(_mid, lower)], "
                             "[hi - mid for mid, hi in zip(_mid, upper)]]\n";
                        o << "target.errorbar(x, _mid, yerr=_yerr, fmt='none', "
                             "ecolor=kw.get('color', 'C0'), elinewidth=kw['linewidth'], "
                             "capsize=2, label=kw['label'], zorder=2)\n";
                    }
                    // Use a distinct marker collection to preserve the actual
                    // estimate, which is not necessarily the midpoint.
                    o << "target.scatter(x, y, s=12, color=kw.get('color', 'C0'), "
                         "zorder=3)\n";
                    break;
                }
                case Style::Lines:
                    o << "target.plot(x, y, zorder=3, **kw)\n";
                    break;
                case Style::Points:
                    // Store the actual Matplotlib artist, so hover labels use the
                    // final coordinates (including the polar-to-Cartesian transform).
                    o << "_gp_hover_artist = target.scatter(x, y, s=" << std::setprecision(17)
                      << (18 * s.point_size * s.point_size) << ", **kw)\n";
                    o << "_gp_hover_artists.append(_gp_hover_artist)\n";
                    break;
                case Style::Dots:
                    o << "target.scatter(x, y, s=" << std::setprecision(17)
                      << (4 * s.point_size * s.point_size) << ", **kw)\n";
                    break;
                case Style::LinesPoints:
                    o << "_gp_hover_artist, = target.plot(x, y, marker='o', markersize="
                      << std::setprecision(17) << (6 * s.point_size) << ", zorder=3, **kw)\n";
                    o << "_gp_hover_artists.append(_gp_hover_artist)\n";
                    break;
                case Style::Impulses:
                    o << "target.vlines(x, 0, y, **kw)\n";
                    break;
                case Style::Steps:
                    o << "target.step(x, y, where='post', **kw)\n";
                    break;
                case Style::Histograms: {
                    // Rowstacked histograms accumulate contributions at each row index.
                    o << "kw.pop('linewidth', None)\n";
                    if (p.histogram_clustered) {
                        const double slot =
                            p.box_width.value_or(0.9) /
                            (static_cast<double>(histogram_count) + p.histogram_gap);
                        o << "_gp_hist_width = " << std::setprecision(17) << slot << "\n";
                        o << "_gp_hist_x = [v + (_gp_hist_series - (" << histogram_count
                          << " - 1)/2.0) * _gp_hist_width for v in x]\n";
                        o << "target.bar(_gp_hist_x, y, width=_gp_hist_width*0.95, alpha="
                          << p.fill_alpha << ", zorder=1, **kw)\n";
                        o << "_gp_hist_series += 1\n";
                    } else if (p.histogram_rowstacked) {
                        o << "_hist_bottom = [_hist_positive.get(v, 0.0) if h >= 0 "
                             "else _hist_negative.get(v, 0.0) for v, h in zip(x, y)]\n";
                        o << "target.bar(x, y, bottom=_hist_bottom, width=0.8, alpha="
                          << p.fill_alpha << ", zorder=1, **kw)\n";
                        o << "for _hx, _hy, _hb in zip(x, y, _hist_bottom):\n";
                        o << "    if _hy >= 0: _hist_positive[_hx] = _hb + _hy\n";
                        o << "    else: _hist_negative[_hx] = _hb + _hy\n";
                    } else {
                        o << "target.bar(x, y, width=0.8, alpha=" << p.fill_alpha
                          << ", zorder=1, **kw)\n";
                    }
                    break;
                }
                case Style::BoxXY: {
                    // Gnuplot boxxy uses independent horizontal/vertical half-sizes.
                    // Rectangles keep the source centers and the current fill density.
                    o << "from matplotlib.patches import Rectangle\n";
                    o << "_gp_box_dx = [";
                    for (size_t k = 0; k < s.box_half_width.size(); ++k) {
                        if (k)
                            o << ", ";
                        o << std::setprecision(17) << s.box_half_width[k];
                    }
                    o << "]\n_gp_box_dy = [";
                    for (size_t k = 0; k < s.box_half_height.size(); ++k) {
                        if (k)
                            o << ", ";
                        o << std::setprecision(17) << s.box_half_height[k];
                    }
                    o << "]\n";
                    o << "for _bx, _by, _dx, _dy in zip(x, y, _gp_box_dx, _gp_box_dy):\n";
                    o << "    target.add_patch(Rectangle((_bx - _dx, _by - _dy), "
                         "2 * _dx, 2 * _dy, facecolor=kw.get('color', 'C0'), "
                         "edgecolor=kw.get('color', 'C0'), linewidth=kw['linewidth'], "
                         "alpha="
                      << p.fill_alpha << ", label=kw['label'], zorder=1))\n";
                    break;
                }
                case Style::Boxes: {
                    // Matplotlib bar widths are always in x-axis units. Gnuplot's default
                    // derives its width from point spacing, not from a fixed value of 0.8.
                    o << "_box_steps = [abs(x[i+1] - x[i]) for i in range(len(x)-1) if "
                         "x[i+1] != "
                         "x[i]]\n";
                    o << "_box_spacing = min(_box_steps) if _box_steps else 1.0\n";
                    if (p.box_width) {
                        o << "_box_width = " << std::setprecision(17) << *p.box_width;
                        if (p.box_width_relative) {
                            o << " * _box_spacing";
                        }
                        o << "\n";
                    } else {
                        o << "_box_width = 0.8 * _box_spacing\n";
                    }
                    if (!p.box_width) {
                        // Dense step-sampled histograms (as emitted by PARMA) repeat the same
                        // bin height at many consecutive x positions. Merge those plateaus
                        // into rectangles, while preserving ordinary histograms
                        // point-for-point.
                        o << "_box_centers, _box_heights, _box_widths = [], [], []\n";
                        o << "_box_i = 0\n";
                        o << "while _box_i < len(x):\n";
                        o << "    _box_j = _box_i + 1\n";
                        o << "    while _box_j < len(x) and y[_box_j] == y[_box_i] "
                             "and abs((x[_box_j] - x[_box_j-1]) - _box_spacing) <= "
                             "max(1e-3 * _box_spacing, 1e-12):\n";
                        o << "        _box_j += 1\n";
                        o << "    if _box_j - _box_i >= 3:\n";
                        o << "        if y[_box_i] != 0:\n";
                        o << "            _box_centers.append((x[_box_i] + x[_box_j-1]) / "
                             "2)\n";
                        o << "            _box_heights.append(y[_box_i])\n";
                        o << "            _box_widths.append(x[_box_j-1] - x[_box_i] + "
                             "_box_spacing)\n";
                        o << "    else:\n";
                        o << "        for _box_k in range(_box_i, _box_j):\n";
                        o << "            if y[_box_k] != 0:\n";
                        o << "                _box_centers.append(x[_box_k])\n";
                        o << "                _box_heights.append(y[_box_k])\n";
                        o << "                _box_widths.append(_box_width)\n";
                        o << "    _box_i = _box_j\n";
                        o << "target.bar(_box_centers, _box_heights, width=_box_widths, "
                             "alpha="
                          << p.fill_alpha << ", zorder=1, **kw)\n";
                    } else {
                        // Explicit gnuplot box widths must not be inferred from repeated
                        // values.
                        if (!s.palette_values.empty()) {
                            o << "kw.pop('color', None)\n";
                            o << "target.bar(x, y, width=_box_width, color=_gp_palette_colors, "
                                 "alpha="
                              << p.fill_alpha << ", zorder=1, **kw)\n";
                        } else {
                            o << "target.bar(x, y, width=_box_width, alpha=" << p.fill_alpha
                              << ", zorder=1, **kw)\n";
                        }
                    }
                    break;
                }
            }
        }
        // Match gnuplot's border bitmask (bottom=1, left=2, top=4, right=8).
        o << "for side, bit in [('bottom',1),('left',2),('top',4),('right',8)]:\n";
        o << "    ax.spines[side].set_visible(bool(" << p.border << " & bit))\n";
        if (!p.border_color.empty()) {
            o << "    ax.spines[side].set_color(" << pystr(p.border_color) << ")\n";
        }
        if (!p.mirror_tics || !p.y.tics.mirror) {
            o << "ax.tick_params(top=False, right=False)\n";
        }
        o << "ax.set_title(" << pystr(p.title) << ")\nax.set_xlabel(" << pystr(p.x.label)
          << ")\nax.set_ylabel(" << pystr(p.y.label) << ")\n";
        if (twin) {
            o << "ax2.set_ylabel(" << pystr(p.y2.label) << ")\n";
        }
        if (p.x.min) {
            o << "ax.set_xlim(left=" << *p.x.min << ")\n";
        }
        if (p.x.max) {
            o << "ax.set_xlim(right=" << *p.x.max << ")\n";
        }
        if (p.y.min) {
            o << "ax.set_ylim(bottom=" << *p.y.min << ")\n";
        }
        if (p.y.max) {
            o << "ax.set_ylim(top=" << *p.y.max << ")\n";
        }
        if (p.x.log) {
            o << "ax.set_xscale('log', base=" << p.x.log_base << ")\n";
        }
        if (p.y.log) {
            o << "ax.set_yscale('log', base=" << p.y.log_base << ")\n";
        }
        if (twin) {
            if (p.y2.min) {
                o << "ax2.set_ylim(bottom=" << *p.y2.min << ")\n";
            }
            if (p.y2.max) {
                o << "ax2.set_ylim(top=" << *p.y2.max << ")\n";
            }
            if (p.y2.log) {
                o << "ax2.set_yscale('log', base=" << p.y2.log_base << ")\n";
            }
        }
        if (p.axis_offsets) {
            // Bare numeric offsets add to the data limits, not to fractions
            // of the axes width or height.
            const auto& offsets = *p.axis_offsets;
            o << "_gp_x0, _gp_x1 = ax.dataLim.intervalx\n";
            o << "_gp_y0, _gp_y1 = ax.dataLim.intervaly\n";
            // Apply offsets to the automatic side even when the opposite
            // limit was fixed explicitly (e.g. `set yrange [0:*]`).
            if (!p.x.log) {
                if (!p.x.min)
                    o << "ax.set_xlim(left=_gp_x0 - " << offsets[0] << ")\n";
                if (!p.x.max)
                    o << "ax.set_xlim(right=_gp_x1 + " << offsets[1] << ")\n";
            }
            if (!p.y.log) {
                if (!p.y.min)
                    o << "ax.set_ylim(bottom=_gp_y0 - " << offsets[3] << ")\n";
                if (!p.y.max)
                    o << "ax.set_ylim(top=_gp_y1 + " << offsets[2] << ")\n";
            }
        }
        if (p.graph_offsets) {
            // Convert graph-relative fractions to data-coordinate extensions.
            // Unlike symmetric ax.margins(), this preserves independent sides.
            const auto& offsets = *p.graph_offsets;
            o << "_gp_x0, _gp_x1 = ax.dataLim.intervalx\n";
            o << "_gp_y0, _gp_y1 = ax.dataLim.intervaly\n";
            if (!p.x.min && !p.x.max && !p.x.log) {
                o << "if _gp_x1 > _gp_x0:\n";
                o << "    _gp_span = (_gp_x1 - _gp_x0) / " << (1.0 - offsets[0] - offsets[1])
                  << "\n";
                o << "    ax.set_xlim(_gp_x0 - " << offsets[0] << " * _gp_span, _gp_x1 + "
                  << offsets[1] << " * _gp_span)\n";
            }
            if (!p.y.min && !p.y.max && !p.y.log) {
                o << "if _gp_y1 > _gp_y0:\n";
                o << "    _gp_span = (_gp_y1 - _gp_y0) / " << (1.0 - offsets[2] - offsets[3])
                  << "\n";
                o << "    ax.set_ylim(_gp_y0 - " << offsets[3] << " * _gp_span, _gp_y1 + "
                  << offsets[2] << " * _gp_span)\n";
            }
        }
        if (p.xzeroaxis) {
            // A zero reference axis must not enlarge the data-driven y range.
            // Explicit gnuplot yrange bounds have already been applied above.
            o << "_gp_ymin, _gp_ymax = ax.get_ylim()\n";
            o << "if _gp_ymin <= 0 <= _gp_ymax:\n";
            o << "    ax.axhline(0, color=" << pystr(mpl_color(p.xzeroaxis_color))
              << ", linewidth=" << std::setprecision(17) << p.xzeroaxis_width << ", zorder=0)\n";
            o << "    ax.set_ylim(_gp_ymin, _gp_ymax)\n";
        }
        if (p.yzeroaxis) {
            // Likewise the vertical x=0 reference line must not change x limits.
            o << "_gp_xmin, _gp_xmax = ax.get_xlim()\n";
            o << "if _gp_xmin <= 0 <= _gp_xmax:\n";
            o << "    ax.axvline(0, color=" << pystr(mpl_color(p.yzeroaxis_color))
              << ", linewidth=" << std::setprecision(17) << p.yzeroaxis_width << ", zorder=0)\n";
            o << "    ax.set_xlim(_gp_xmin, _gp_xmax)\n";
        }
        if (p.box_aspect_ratio)
            o << "ax.set_box_aspect(" << std::setprecision(17) << *p.box_aspect_ratio << ")\n";
        if (p.equal_units) {
            // A negative gnuplot ratio of -1 preserves equal lengths per data
            // unit while allowing a non-square axes rectangle.
            o << "ax.set_aspect('equal', adjustable='box')\n";
        }
        if (p.square) {
            // Keep the axes box square and Cartesian units equally scaled, even
            // when the document's terminal or multiplot panel is rectangular.
            o << "ax.set_box_aspect(1)\n";
            o << "ax.set_aspect('equal', adjustable='datalim')\n";
        }
        // Gnuplot rectangles can use data, graph (axes), screen (figure), or
        // mixed data-x/graph-y coordinates. 'behind' objects stay below data.
        for (const auto& rect : p.rectangles) {
            o << "from matplotlib.patches import Rectangle\n";
            // A full-figure screen background belongs to the Figure patch:
            // otherwise an opaque Axes patch can hide it unpredictably.
            if (rect.coordinates == Plot::Rectangle::Coordinates::Screen && rect.x0 == 0 &&
                rect.y0 == 0 && rect.x1 == 1 && rect.y1 == 1) {
                o << "fig.patch.set_facecolor(" << pystr(rect.color) << ")\n";
                continue;
            }
            // The graph background can directly color the Axes patch, which
            // guarantees proper layering under ticks, grid lines and artists.
            if (rect.coordinates == Plot::Rectangle::Coordinates::Graph && rect.x0 == 0 &&
                rect.y0 == 0 && rect.x1 == 1 && rect.y1 == 1) {
                o << "ax.set_facecolor(" << pystr(rect.color) << ")\n";
                continue;
            }
            const bool screen = rect.coordinates == Plot::Rectangle::Coordinates::Screen;
            if (rect.coordinates == Plot::Rectangle::Coordinates::DataXGraphY)
                o << "from matplotlib.transforms import blended_transform_factory\n";
            o << (screen ? "fig.add_artist(Rectangle((" : "ax.add_patch(Rectangle((")
              << std::setprecision(17) << rect.x0 << ", " << rect.y0 << "), " << rect.x1 - rect.x0
              << ", " << rect.y1 - rect.y0 << ", facecolor=" << pystr(rect.color)
              << ", alpha=" << rect.alpha
              << ", edgecolor='none', clip_on=" << (rect.clip ? "True" : "False");
            if (rect.coordinates == Plot::Rectangle::Coordinates::Graph)
                o << ", transform=ax.transAxes";
            if (screen)
                o << ", transform=fig.transFigure";
            if (rect.coordinates == Plot::Rectangle::Coordinates::DataXGraphY)
                o << ", transform=blended_transform_factory(ax.transData, ax.transAxes)";
            o << ", zorder=" << (rect.behind ? "-1" : "2") << "))\n";
        }
        // Piechart objects and graph-relative labels must use the same square
        // axes transform; otherwise screen fractions stretch a circle into an
        // ellipse on non-square output terminals.
        if (!p.sectors.empty())
            o << "ax.set_box_aspect(1)\nax.set_axis_off()\n";
        for (const auto& sector : p.sectors) {
            o << "from matplotlib.patches import Wedge\n";
            o << "ax.add_patch(Wedge((" << std::setprecision(17) << sector.cx << ", " << sector.cy
              << "), " << sector.radius << ", " << sector.start << ", " << sector.end
              << ", transform=ax.transAxes, facecolor="
              << pystr("C" + std::to_string((sector.line_type - 1) % 10))
              << ", edgecolor='white', linewidth=0.7, clip_on=False, zorder=3))\n";
        }
        // Loading arrows belong to the current data coordinate system, not
        // the secondary PCA loading tic axes or the full-figure coordinates.
        for (const auto& arrow : p.arrows) {
            o << "from matplotlib.patches import FancyArrowPatch\n";
            o << "ax.add_patch(FancyArrowPatch((" << std::setprecision(17) << arrow.x0 << ", "
              << arrow.y0 << "), (" << arrow.x1 << ", " << arrow.y1
              << "), arrowstyle='->', mutation_scale=10, shrinkA=0, shrinkB=0, "
              << "linewidth=" << arrow.width << ", color=" << pystr(mpl_color(arrow.color))
              << ", zorder=4))\n";
        }
        // Gnuplot labels may use either data or axes-relative graph coordinates.
        for (const auto& label : p.labels) {
            if (label.point_marker) {
                // Confidence ellipses mark their estimated coefficient pair.
                std::string color = "C1";
                if (label.point_line_type > 0 &&
                    static_cast<size_t>(label.point_line_type) <= d.linetype_colors.size() &&
                    !d.linetype_colors[label.point_line_type - 1].empty()) {
                    color = mpl_color(d.linetype_colors[label.point_line_type - 1]);
                }
                if (!label.point_color.empty())
                    color = mpl_color(label.point_color);
                const std::string marker = label.point_type == 7 ? "o" : "+";
                o << "ax.plot([" << std::setprecision(17) << label.x << "], [" << label.y
                  << "], marker=" << pystr(marker)
                  << ", linestyle='None', markersize=" << (8 * label.point_size)
                  << ", color=" << pystr(color) << ", zorder=5)\n";
                if (label.text.empty())
                    continue;
                // Gnuplot's offset units are character cells, approximately
                // six points wide/tall at the default font size.
                o << "ax.annotate(" << pystr(label.text) << ", (" << label.x << ", " << label.y
                  << "), xytext=(" << label.offset_x * 6.0 << ", " << label.offset_y * 6.0
                  << "), textcoords='offset points', ha='left', va='bottom')\n";
                continue;
            }
            o << "ax.text(" << std::setprecision(17) << label.x << ", " << label.y << ", "
              << pystr(label.text) << ", ha='"
              << (label.centered        ? "center"
                  : label.right_aligned ? "right"
                                        : "left")
              << "', va='center'";
            if (label.graph_coordinates)
                o << ", transform=ax.transAxes";
            if (!label.text_color.empty())
                o << ", color=" << pystr(mpl_color(label.text_color));
            if (label.font_size)
                o << ", fontsize=" << *label.font_size;
            o << ")\n";
        }
        // Apply named ticks to primary axes. Secondary x/y tic axes are
        // independent.
        emit_tics(o, p.x.tics, "x", "ax", p.xdata_time && p.timefmt == "%s");
        if (!p.histogram_categories.empty()) {
            // xtic(N) supplies category text, while histogram x coordinates
            // are zero-based row indices. Do not apply a numeric x locator.
            o << "ax.set_xticks(list(range(" << p.histogram_categories.size() << ")))\n";
            o << "ax.set_xticklabels([";
            for (size_t j = 0; j < p.histogram_categories.size(); ++j) {
                if (j)
                    o << ", ";
                o << pystr(p.histogram_categories[j]);
            }
            o << "], rotation=" << p.x.tics.rotation << ")\n";
        }
        emit_tics(o, p.y.tics, "y", "ax");
        if (p.mxtics > 1) {
            o << "ax.xaxis.set_minor_locator(AutoMinorLocator(" << p.mxtics << "))\n";
        }
        // Unsetting tics wins over any earlier explicit interval or formatter.
        if (p.xtics_disabled)
            o << "ax.set_xticks([])\n";
        if (p.ytics_disabled)
            o << "ax.set_yticks([])\n";
        if (p.x2.tics.enabled || !p.x2.label.empty() || p.x2.min || p.x2.max) {
            // A specified x2range uses an independent coordinate system. In the
            // residual periodogram, for example, x2 spans four times the x range.
            // A plain secondary_xaxis would incorrectly interpret its tic values
            // in primary-axis coordinates, so use a shared-position twiny axis.
            if (p.x2.min || p.x2.max) {
                o << "top_ax = ax.twiny()\n";
                if (p.x2.min) {
                    o << "top_ax.set_xlim(left=" << *p.x2.min << ")\n";
                }
                if (p.x2.max) {
                    o << "top_ax.set_xlim(right=" << *p.x2.max << ")\n";
                }
            } else {
                // Keep the existing identity mapping when no independent range
                // is given (e.g. linked axes used by libgretl matrix plots).
                o << "top_ax = ax.secondary_xaxis('top')\n";
            }
            o << "top_ax.set_xlabel(" << pystr(p.x2.label) << ")\n";
            if (p.x2.tics.enabled) {
                emit_tics(o, p.x2.tics, "x", "top_ax");
                if (p.mx2tics > 1) {
                    o << "top_ax.xaxis.set_minor_locator(AutoMinorLocator(" << p.mx2tics << "))\n";
                }
            } else {
                // Gnuplot does not enable secondary tics merely by giving a
                // label or setting a numeric range.
                o << "top_ax.set_xticks([])\n";
            }
        }
        if (p.y2.tics.enabled && !twin) {
            // Biplots use y2 coordinates for loading scales independent of the
            // primary score range; preserve their explicit [-1:1] interval.
            if (p.y2.min || p.y2.max) {
                o << "right_ax = ax.twinx()\n";
                if (p.y2.min)
                    o << "right_ax.set_ylim(bottom=" << *p.y2.min << ")\n";
                if (p.y2.max)
                    o << "right_ax.set_ylim(top=" << *p.y2.max << ")\n";
            } else {
                o << "right_ax = ax.secondary_yaxis('right')\n";
            }
            emit_tics(o, p.y2.tics, "y", "right_ax");
            if (p.my2tics > 1) {
                o << "right_ax.yaxis.set_minor_locator(AutoMinorLocator(" << p.my2tics << "))\n";
            }
        } else if (p.y2.tics.enabled) {
            emit_tics(o, p.y2.tics, "y", "ax2");
        }
        if (p.grid_x) {
            o << "ax.grid(True, axis='x')\n";
        }
        if (p.grid_y) {
            o << "ax.grid(True, axis='y')\n";
        }
        if (p.legend) {
            o << "handles, labels = ax.get_legend_handles_labels()\n";
            if (twin) {
                o << "h2, l2 = ax2.get_legend_handles_labels()\nhandles += h2\nlabels "
                     "+= l2\n";
            }
            if (p.legend_outside) {
                // Anchor the legend outside the axes according to gnuplot key options.
                const auto& h = p.legend_horizontal;
                const auto& v = p.legend_vertical;
                const std::string loc = h == "center"
                                          ? (v == "top" ? "lower center" : "upper center")
                                          : std::string(v == "top"      ? "upper "
                                                        : v == "bottom" ? "lower "
                                                                        : "center ") +
                                                (h == "left" ? "right" : "left");
                const std::string x = h == "left" ? "-0.02" : h == "right" ? "1.02" : "0.5";
                // A below-centered key needs room for the x tick labels and
                // xlabel; anchoring it at -0.02 would overlap both.
                const std::string y = v == "top"    ? "1.02"
                                    : v == "bottom" ? (h == "center" ? "-0.16" : "-0.02")
                                                    : "0.5";
                // Long vertical outside legends need multiple columns and more figure
                // width. Compute the column count at runtime from the actual figure
                // height.
                if (h == "left" || h == "right") {
                    o << "if handles:\n";
                    o << "    _key_rows = max(1, int(fig.get_size_inches()[1] * 72 / "
                         "15))\n";
                    o << "    _key_cols = max(1, (len(handles) + _key_rows - 1) // "
                         "_key_rows)\n";
                    // Preserve the requested canvas; only implicit sizes may grow.
                    if (!d.explicit_size) {
                        o << "    if _key_cols > 1:\n";
                        o << "        _key_width, _key_height = fig.get_size_inches()\n";
                        o << "        fig.set_size_inches(_key_width + 1.0 * (_key_cols - "
                             "1), "
                             "_key_height, forward=True)\n";
                    }
                    o << "    ax.legend(handles, labels, loc=" << pystr(loc) << ", bbox_to_anchor=("
                      << x << ", " << y << "), ncol=_key_cols)\n";
                } else {
                    o << "if handles: ax.legend(handles, labels, loc=" << pystr(loc)
                      << ", bbox_to_anchor=(" << x << ", " << y << "))\n";
                }
            } else {
                o << "if handles: ax.legend(handles, labels"
                  << (p.legend_location.empty() ? "" : ", loc=" + pystr(p.legend_location))
                  << ")\n";
            }
        }
    }
    if (!d.positioned_multiplot) {
        // Keep explicitly skipped cells invisible, including holes in the grid.
        o << "for _gp_index, _gp_ax in enumerate(axes):\n";
        o << "    if _gp_index not in {";
        for (size_t j = 0; j < d.plots.size(); ++j) {
            if (j)
                o << ", ";
            o << d.plots[j].panel_index;
        }
        o << "}: _gp_ax.set_visible(False)\n";
        // Reserve space for a multiplot heading when one is present.
        // tight_layout also accounts for legends attached outside the axes.
        o << (d.multiplot_title.empty() ? "fig.tight_layout()\n"
                                        : "fig.tight_layout(rect=(0, 0, 1, 0.94))\n");
    }
    if (manual_margins) {
        // Apply margins after tight_layout, otherwise it would overwrite the
        // manually requested axis bounds. Character dimensions approximate
        // gnuplot's terminal font using Matplotlib's configured point size.
        o << "_gp_font_pt = plt.rcParams['font.size']\n"
             "_gp_char_w = 0.6 * _gp_font_pt / (72 * fig.get_size_inches()[0])\n"
             "_gp_char_h = _gp_font_pt / (72 * fig.get_size_inches()[1])\n"
             "for _gp_ax, _gp_margins, _gp_region in _gp_manual_margins:\n"
             "    _gp_rect = _gp_ax.get_position()\n"
             "    _gp_left, _gp_bottom, _gp_right, _gp_top = (_gp_rect.x0, _gp_rect.y0, "
             "_gp_rect.x1, _gp_rect.y1)\n"
             "    _gp_rx, _gp_ry, _gp_rw, _gp_rh = _gp_region\n"
             "    for _gp_index, _gp_spec in enumerate(_gp_margins):\n"
             "        if _gp_spec is None: continue\n"
             "        _gp_value, _gp_screen = _gp_spec\n"
             "        _gp_margin = _gp_value * (_gp_char_w if _gp_index < 2 else _gp_char_h)\n"
             "        if _gp_index == 0: _gp_left = _gp_value if _gp_screen else _gp_rx + "
             "_gp_margin\n"
             "        elif _gp_index == 1: _gp_right = _gp_value if _gp_screen else _gp_rx + "
             "_gp_rw - _gp_margin\n"
             "        elif _gp_index == 2: _gp_bottom = _gp_value if _gp_screen else _gp_ry + "
             "_gp_margin\n"
             "        else: _gp_top = _gp_value if _gp_screen else _gp_ry + _gp_rh - _gp_margin\n"
             "    if _gp_left >= _gp_right or _gp_bottom >= _gp_top:\n"
             "        raise ValueError('invalid gnuplot margin geometry')\n"
             "    _gp_ax.set_position([_gp_left, _gp_bottom, _gp_right - _gp_left, _gp_top - "
             "_gp_bottom])\n";
    }
    if (positioned_colorboxes) {
        // Explicit Gnuplot colorboxes use fixed screen coordinates unaffected
        // by adjustments to regular Matplotlib subplot axes.
        o << "for _gp_mappable, _gp_bounds, _gp_label in _gp_manual_colorbars:\n"
             "    _gp_colorbox_ax = fig.add_axes(_gp_bounds)\n"
             "    _gp_colorbar = fig.colorbar(_gp_mappable, cax=_gp_colorbox_ax)\n"
             "    if _gp_label: _gp_colorbar.set_label(_gp_label)\n";
    }
    if (hover_points)
        emit_point_hover(o);
    // Generated scripts are display-neutral by default; --add-show explicitly
    // requests an interactive display statement at the end of the script.
    if (show_) {
        o << "plt.show()\n";
    }
    return o.str();
}
} // namespace gptranslate
