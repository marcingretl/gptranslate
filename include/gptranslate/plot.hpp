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

#pragma once
#include <array>
#include <cstddef>
#include <map>
#include <optional>
#include <string>
#include <vector>
namespace gptranslate {
struct Point {
    double x{}, y{};
};
enum class Style {
    Lines,
    Points,
    LinesPoints,
    Impulses,
    Steps,
    Boxes,
    Histograms,
    Dots,
    FilledCurve,
    ErrorBars,
    XErrorBars,
    Candlesticks,
    BoxXY
};
struct Series {
    std::string title, color;
    // Distinguish an explicitly selected plot color or line type from palette
    // fallback.
    bool explicit_color{false};
    // Eight-digit Gnuplot 0xAARRGGBB embeds transparency in the first byte.
    std::optional<double> color_alpha;
    Style style{Style::Lines};

    // Gnuplot numeric dash type, 1-5: solid, dashed, dotted,
    // dash-dot and dash-dot-dot.
    int dash_type{1};
    // Original gnuplot line type; zero marks the dotted boxplot notch bounds.
    int line_type{-1};
    int yaxis{1};
    double width{1.5};
    // Global pointsize multiplier in effect when this series was parsed.
    double point_size{1.0};
    // Constant functions are independent of inline or named data sources.
    std::optional<double> constant_y;
    // Affine function y = intercept + slope*x, independent of data rows.
    std::optional<std::pair<double, double>> linear_y;
    // Validated gnuplot analytic expression translated into Python syntax.
    std::optional<std::string> analytic_y;
    std::vector<Point> points;
    // Error bars store both bounds independently of their point estimates.
    std::vector<double> lower;
    // Upper boundary values for filled curves and error bars, aligned with points.
    std::vector<double> upper;
    // Candlestick columns: x, box bottom, whisker bottom, whisker top, box top.
    std::vector<double> candle_low, candle_high, candle_top;
    // BoxXY stores rectangle half-widths and half-heights per data row.
    std::vector<double> box_half_width, box_half_height;
    // A sixth using field may supply a per-candle/box palette coordinate.
    std::vector<double> palette_values;
};
struct Tic {
    std::string label;
    double position{};
};
struct Tics {
    bool enabled{false};
    std::vector<Tic> explicit_tics;
    std::optional<double> interval;
    std::optional<double> start,
        end; // Optional gnuplot start,incr[,end] tic sequence.
    std::string format;
    std::optional<double> major_scale, minor_scale;
    double rotation{0};
    bool outward{false};
    // An explicit in/out directive overrides Matplotlib's tick direction.
    bool direction_explicit{false};
    bool mirror{true};
    // Optional size requested by the gnuplot tic font modifier.
    std::optional<double> font_size{};
    // Gnuplot offsets tick-label text in character units along screen x/y.
    std::optional<std::array<double, 2>> label_offset;
    // Explicit tc rgb/textcolor rgb colors the tick labels, not tick marks.
    std::string label_color;
};
struct Axis {
    std::string label;
    // Optional gnuplot label styling, currently used for 3D z-axis labels.
    std::optional<double> label_font_size, label_rotation;
    std::optional<double> min, max;
    bool log{false};
    double log_base{10.0};
    Tics tics;
};
// Rectangular numeric grid in gnuplot matrix row order (bottom row first).
struct ImageMatrix {
    std::vector<std::vector<double>> rows;
};
// Text labels attached to numeric matrix cells. The coordinates and values
// follow gnuplot's matrix pseudo-columns ($1, $2, $3).
// Gnuplot `splot ... matrix with lines` can request contours viewed from
// above. Keep this two-dimensional grid separate from 3D surfaces.
// A matrix-valued pm3d surface; unlike flat contours, it requires a 3D axis.
struct SurfaceGrid {
    ImageMatrix matrix;
    // XYZ data use actual coordinates rather than matrix pseudo-columns.
    std::vector<std::array<double, 3>> xyz_points;
    // Optional gnuplot dgrid3d parameters: x size, y size and qnorm power.
    std::optional<std::array<int, 3>> dgrid3d;
};
struct ContourGrid {
    ImageMatrix matrix;
    // Scattered XYZ input can be interpolated onto a regular map grid.
    std::vector<std::array<double, 3>> xyz_points;
    std::optional<std::array<int, 3>> dgrid3d;
    // With pm3d and map view, render filled cells instead of contour lines.
    bool filled_map{false};
    // A count requests automatic levels; an explicit vector uses exact values.
    int level_count{0};
    std::vector<double> levels;
    // The first contour linetype selects colors from global `set linetype`.
    std::vector<std::string> colors;
    std::vector<double> widths;
};
struct MatrixLabels {
    ImageMatrix matrix;
    std::string format;
    // Optional gnuplot enhanced-text size (e.g. {/=12 \%.1f}).
    std::optional<int> font_size;
    // Only conditional `tc rgb var` labels compute their color per cell.
    bool conditional_color{false};
    double threshold{};
    std::string comparison;
    std::string below_color, otherwise_color;
};
// Gnuplot color-axis range and piecewise-defined color palette.
struct PaletteStop {
    double value{};
    std::string color;
    // An RGB stop retains full normalized precision instead of rounding to hex.
    std::optional<std::array<double, 3>> rgb;
};
struct ColorScale {
    std::optional<double> min, max;
    std::vector<PaletteStop> stops;
    // `set palette negative` reverses the color lookup, not the data values.
    bool negative{false};
    std::string label; // title of the colorbox (set cblabel)
};
// A map-view XYZ splot colors XY lines or points by its third data column.
struct PaletteXY {
    Style style{Style::Lines};
    double width{2.0};
    std::vector<std::array<double, 3>> points; // x, y, palette value
};
struct Plot {
    struct Label {
        std::string text;
        double x{}, y{};
        // Graph coordinates are relative to the axes rectangle, not data values.
        bool graph_coordinates{false};
        // Gnuplot defaults to left alignment unless `center` is requested.
        bool centered{false};
        // Explicit `right` aligns the text endpoint with its coordinate.
        bool right_aligned{false};
        // Labels may include a point marker at a data coordinate and a
        // gnuplot character-cell offset from that marker.
        bool point_marker{false};
        double offset_x{0}, offset_y{0};
        int point_line_type{-1};
        // Point-only labels use their own marker type, color and size.
        int point_type{1};
        double point_size{1.0};
        std::string point_color{};
        // `tc rgb` applies to label text independently of point markers.
        std::string text_color{};
        // Per-label gnuplot `font ",10"` overrides the default text size.
        std::optional<double> font_size{};
    };
    std::vector<Label> labels;
    // Persistent gnuplot arrows are drawn in data coordinates. Numbered arrows
    // can be replaced or unset; an id of zero means an auto-numbered arrow.
    struct Arrow {
        int id{0};
        double x0{}, y0{}, x1{}, y1{};
        int line_type{1};
        double width{1.0};
        std::string color;
    };
    std::vector<Arrow> arrows;
    struct CircleSector {
        int id{};
        double start{}, end{360.0};
        double cx{0.5}, cy{0.5}, radius{0.25};
        int line_type{1};
    };
    struct Rectangle {
        enum class Coordinates { Data, Graph, Screen, DataXGraphY };
        int id{};
        double x0{}, y0{}, x1{}, y1{};
        std::string color;
        double alpha{1.0};
        bool clip{true};
        // Graph uses the axes box and screen uses the entire figure.
        // DataXGraphY combines horizontal data units with vertical axes fractions.
        Coordinates coordinates{Coordinates::Data};
        bool behind{false};
    };
    // Gnuplot objects are independent of ordinary data series.
    std::vector<CircleSector> sectors;
    std::vector<Rectangle> rectangles;
    bool xtics_disabled{false}, ytics_disabled{false};
    // Gnuplot offsets in graph-relative units: left, right, top, bottom.
    std::optional<std::array<double, 4>> graph_offsets;
    // Numeric offsets are additive extensions in x/y data units.
    std::optional<std::array<double, 4>> axis_offsets;
    // Size multiplier established by set pointsize for subsequent plot items.
    double point_size{1.0};
    // Polar data columns are angle (radians) and radius, not Cartesian x/y.
    bool polar{false};
    // `set size square` fixes the axes geometry, unlike a multiplot panel size.
    bool square{false};
    // `set size ratio -1` makes x and y data units equally long.
    bool equal_units{false};
    // A positive `set size ratio` specifies axes height/width in screen units.
    std::optional<double> box_aspect_ratio;
    bool ztics_disabled{false};
    // Gnuplot multiplot placement, normalized to the figure dimensions.
    double origin_x{0.0}, origin_y{0.0};
    double size_x{1.0}, size_y{1.0};
    // Optional manual margins in gnuplot order: left, right, bottom, top.
    // Values are character units unless `at screen` was selected.
    struct Margin {
        double value{};
        bool at_screen{false};
    };
    std::array<std::optional<Margin>, 4> margins;
    std::string title;
    // Zero-based cell in a multiplot layout; skipped cells have no Plot.
    std::size_t panel_index{0};
    Axis x, y, x2, y2, z;
    // True 3D view angles are independent of the flat `set view map` mode.
    std::optional<double> view_elevation, view_azimuth;
    // Preserve gnuplot time-axis settings for backend conversion.
    bool xdata_time{false};
    std::string timefmt;
    // Primary and secondary minor-tic subdivisions in gnuplot units.
    int mxtics{0}, mx2tics{0}, my2tics{0};
    bool autoscale_fix{false}, link_x{false}, link_y{false};
    bool grid_x{false}, grid_y{false}, legend{true};
    std::string legend_location;
    // Placement outside the axes and requested horizontal/vertical alignment.
    bool legend_outside{false};
    std::string legend_horizontal{"right"}, legend_vertical{"center"};
    // Gnuplot colorbox visibility applies to palette-based matrix images.
    bool colorbox{true};
    // User-positioned colorbox rectangle in screen/figure fractions:
    // left, bottom, width, height. Missing value selects default placement.
    std::optional<std::array<double, 4>> colorbox_position;
    bool mirror_tics{true}, xzeroaxis{false}, yzeroaxis{false};
    // Explicit styles on gnuplot's zero reference axes are independent of
    // the ordinary series palette and do not change axis autoscaling.
    std::string xzeroaxis_color{"gray"}, yzeroaxis_color{"gray"};
    double xzeroaxis_width{0.7}, yzeroaxis_width{0.7};
    // Approximate gnuplot solid fill density for box-style plots.
    double fill_alpha{1.0};
    // Gnuplot rowstacked histograms accumulate each row across series.
    bool histogram_rowstacked{false};
    // Clustered histograms place each series side by side within a category.
    bool histogram_clustered{false};
    double histogram_gap{1.0};
    // Category labels are sourced from using ...:xtic(N), not numeric x data.
    std::vector<std::string> histogram_categories;
    // Optional gnuplot box width: relative to point spacing or absolute x units.
    std::optional<double> box_width;
    bool box_width_relative{false};
    int border{15};
    std::string border_color;
    std::vector<Series> series;
    // Geoplot's indexed filledcurves are closed polygons, not confidence bands.
    // Each indexed data group carries one quantitative palette coordinate.
    struct MapPolygon {
        // One data index may contain disconnected rings separated by blank lines.
        std::vector<std::vector<Point>> rings;
        double palette_value{};
    };
    std::vector<MapPolygon> polygons;
    std::vector<ImageMatrix> images;
    std::vector<ContourGrid> contours;
    // Render real 3D matrix surfaces separately from projected contours.
    std::vector<SurfaceGrid> surfaces;
    std::vector<PaletteXY> palette_xy;
    std::vector<MatrixLabels> matrix_labels;
    ColorScale colors;
};
struct Document {
    // Named gnuplot data blocks, preserving their original rows.
    std::map<std::string, std::vector<std::string>> data_blocks;
    std::vector<Plot> plots;
    std::vector<std::string> linetype_colors;
    // Line widths are retained separately for contour level styles.
    std::vector<double> linetype_widths;
    std::string output, terminal{"pngcairo"};
    int width{800}, height{600};
    // A libgretl plot-size comment fixes the overall figure dimensions.
    bool explicit_size{false};
    bool multiplot{false};
    // Overall figure title from set multiplot ... title.
    std::string multiplot_title;
    // True when panels are positioned explicitly using size/origin.
    bool positioned_multiplot{false};
    int rows{1}, cols{1};
};
struct Diagnostic {
    size_t line{};
    std::string message;
};
struct ParseResult {
    Document document;
    std::vector<Diagnostic> errors, warnings;
};
} // namespace gptranslate
