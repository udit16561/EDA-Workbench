# Explore with charts

## Add a chart
Open Explore, or use the Charts menu: Add time-series chart, Add histogram, Add scatter / density or Add correlation heatmap. Choose the columns in the chart's panel. A histogram shows how the values of one column are spread.

## Chart gallery
Explore > + Chart (or Charts > Chart gallery…) lists the charts by the question they answer: Compare, Trend, Part-to-whole, Distribution, Relationship and Direction. A chart the dataset cannot draw shows a lock and says which columns it needs. Every gallery chart has Options (stacking, horizontal bars, order, top N + Other, markers, line shape, data labels), a chart type list, Customize and Export (PNG, SVG and the values as CSV), and can be added to the report.

## Line, area, column and combo charts
A line or area chart shows a measure over time (pick the time step: hour, day, week or month); a split column draws one line per group, side by side, stacked or as 100 %. A column chart compares a measure per category, largest first, with the smaller categories in Other. A combo chart draws columns and a line with its own y axis on the right, for two measures with different units.

## Pie, donut and waterfall charts
To make a pie chart or a donut chart, click + Chart in Explore and pick Pie or Donut under Part-to-whole. A pie or donut chart shows the share of each category in a total; the donut writes the total in its centre. Keep it to a few slices: the rest is grouped as Other. A waterfall chart shows how each category adds to or takes away from a running total.

## Rose, radar, bubble and KPI charts
A rose chart shows how often each direction occurs (a column in degrees, north up, clockwise), with the petals split into value classes; Options sets 8, 12, 16 or 36 sectors and rows or share. A radar chart compares 3 to 6 measures per category on spokes. A bubble chart places categories by two measures and sizes them by a third. A KPI card shows one number, with its trend when the dataset has a time column.

## Step line, range area, dual-axis line and slope charts
A step line holds each value until the next one (levels that change in steps, such as prices or settings). A range area draws the average with the min–max band of the rows behind each point (or p10–p90 from Customize > Shading). A dual-axis line draws two measures with their own y axes, left and right, for different units. A slope chart compares each group between the first and the last period: one line per group, rising or falling.

## Histogram, Pareto, treemap and funnel charts
A histogram with density counts the rows in 50 equal bins of a number column and draws the smoothed shape over the bars. A Pareto chart sorts the categories from the largest and adds the running share in % on the right axis, so the few categories that make 80 % stand out. A treemap shows the share of each category as a rectangle sized by its value. A funnel shows each stage as a bar, largest first, with its share of the first stage.

## Change the chart type
The chart type list at the left of a gallery chart's toolbar draws the same columns as another kind (for example bar, line, area or pie). The format goes with it where it applies; the chart stays in its tab.

## Trend tools
Trends on a line, area or step line chart (and Trends… on a time series, which opens the series as a line chart): Values as they are, as % change from the previous point or cumulative; a moving average of 3, 7, 12 or 30 points (trailing: each point averages itself and the points before); a linear trend line with its slope per time step and R², or a LOESS curve; compare with the previous point or the same point a season earlier (dotted); the expected range, the mean ± 2 sd of the 12 points before each point, with a ring on points outside it (it describes the past; it is not a forecast); change points, where the level shifts (binary segmentation of the mean with a penalty of 2·σ²·ln n, σ from the differences between neighbours); and Seasonal pattern…, a classical additive decomposition into trend (centred moving average over one season), seasonal (the average of each place in the season) and remainder panels. The season is 24 for hours, 7 for days, 52 for weeks, 12 for months and 4 for quarters; it needs two full seasons.

## My styles
Customize > My styles keeps a chart's look (colours, lines, axes, gridlines, legend, labels, background, trend tools; not its titles or hidden series) under a name. Apply gives another chart that look; "New charts of this kind start with it" makes it the default of that chart kind. Export… writes your styles to a JSON file to share; Import… reads one and refuses the whole file if any entry is unknown or wrong. Styles belong to you, not to a project.

## Customize a chart
Click Customize on any chart: the Chart panel opens its sections. On a time series, histogram, density or other plot: title and subtitle, axis titles, y from and to, log scale, gridlines and reference lines (a value and a target). On a gallery chart, everything below.

## Format a chart
Click Customize on a gallery chart: the Chart panel opens its Format sections. Title and subtitle; axes (titles, y from and to, log scale, number format such as thousands, percent or k/M/G, date format, slanted labels, the right axis of a combo); gridlines; legend position (click a series in the legend to hide it); data labels (position, only the top N); shading (area fill and fade, a min–max or p10–p90 band of the rows behind each point, shade above or below a value, a highlighted range); reference lines (mean, median, a value, a target); a linear or LOESS trend line with R²; series colour, line, marker and bar corners; background, border and corners. Changes show at once, are saved with the project and appear in exports and the report. Copy format and Paste format carry a format to another chart; Reset to theme removes it.

## Chart themes
The Chart panel's Chart theme sets the colours, background, grid, lines, values on the marks and patterns of a chart in one click: Aurora (the default, safe for colour-blind readers), Ocean (blues and teals), Candy (bright, with values), Slate (dark cards) and Print (black and white, with patterns for printing). The colour-blind safe palette can be chosen in every theme; change anything else and the theme shows Custom. Gallery charts grow in when they first draw; Settings > Appearance > Motion: Reduced (or Windows "Show animations" off) turns that off. Maximise (the arrows at the right of a chart's header) hides the side panels so the chart fills the window; click it again to bring them back.

## Large data stays fast
Charts are computed from summaries of the data, not from every row. A badge on the chart says when the picture is based on a sample or on aggregated points; zooming in shows more detail.

## Select and inspect
Drag on a chart to select a range, then click Show rows in Data to see the selected rows in the grid. Click a bar, slice, petal, bubble or point of a gallery chart to filter every other chart on the page by its category (the clicked chart highlights it); Ctrl+click adds or removes a category, clicking the only one again removes it. Esc, Clear filters or Charts > Clear selection removes the whole selection. Point at a mark to see its value, its series and its share (of the category, or of the total); on line, area and combo charts a crosshair marks the point and the tooltip lists every line there.

## Use charts with the keyboard
Tab into a chart, then Tab (or the arrow keys) moves from mark to mark and shows its tooltip; Enter picks the mark for the other charts, Ctrl+Enter adds or removes it, Esc clears every filter. Tab after the last mark moves on to the next control.

## Zoom and pan
On line, area and combo charts of dates or numbers, turn the mouse wheel over the chart to zoom in around a point (dates get finer as you zoom: months, then days) and drag to move the window. On the scatter / density chart the wheel zooms into a window of both axes and Ctrl+drag moves it. Whole range shows everything again. The time series chart zooms the same way (wheel, drag, Whole range).

## Drill down
Double-click a year on a date axis to see its quarters, then a quarter for its months and a month for its days. For names, choose Options > Double-click drills down to (for example from region to shop), then double-click a bar or slice. A row of breadcrumbs shows where you are: click one to go back to it, or click Drill up. A drill filters only that chart.

## Slicers
More charts > Slicer (or Charts > Slicer) adds a slicer that filters every chart on the page and the rows shown in Data. Choose the column: for a category, tick the values to keep (type in Search values to find one; the counts are the rows of each value); for a date or a number, drag From and To. Reset removes the slicer's filter; Esc or Clear filters removes every filter.

## Dashboards
Click Dashboard at the top of Explore to put charts on pages. + Chart adds a chart from the gallery, + Slicer a slicer that filters every tile of the page. Drag a tile by its title to move it and by its corner to resize it; tiles snap to a 12-column grid and the others move down out of the way. With the keyboard, Tab to a tile's title, then the arrows move it and Shift+arrows resize it. KPI cards stay on top. The × on a tile removes it; Undo in the bar that appears (or Ctrl+Z while it shows) puts it back. + Page adds a page; each page keeps its own filters. Auto dashboard fills a page with 4 to 6 tiles chosen from the column roles (cards for the rows and the first measure, a trend over time, a comparison per category, shares, a slicer) and says under each tile why it was chosen; with the Assistant installed it adds one checked line about what the tile shows. Export page… saves the page as PNG or PDF, and the report includes the current page. The pages, tiles, formats and filters are saved with the project; a saved tile that no longer fits the data is left out and the status bar says so.

## Change the look of charts
Settings > Appearance… sets the colours, palette, background, grid, line width, legend and font sizes of all charts. The default palette is safe for colour-blind readers.
