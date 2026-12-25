"use strict";

// Copyright (c) 2019 Maxim Egorushkin. MIT License. See the full licence in file LICENSE.

$(function() {
    Highcharts.setOptions(atomic_queue_theme);

    const spsc_pattern = { pattern: {
        path: {
            d: 'M 0 0 L 10 10 M 9 -1 L 11 1 M -1 9 L 1 11',
            strokeWidth: 4
        },
        width: 10,
        height: 10,
        opacity: 1
    }};

    const settings = Object.fromEntries(Object.entries({
     "boost::lockfree::spsc_queue": $.extend(true, {pattern: {color: '#8E44AD'}}, spsc_pattern),
   "moodycamel::ReaderWriterQueue": $.extend(true, {pattern: {color: '#BA4A00'}}, spsc_pattern),
              "rigtorp::SPSCQueue": $.extend(true, {pattern: {color: '#45B39D'}}, spsc_pattern),
     "Optimist rigtorp::SPSCQueue": $.extend(true, {pattern: {color: '#3B9784'}}, spsc_pattern),
                "pthread_spinlock": '#58D68D',
                      "std::mutex": '#239B56',
                 "tbb::spin_mutex": '#3498DB',
   "tbb::concurrent_bounded_queue": '#9ACCED',
          "boost::lockfree::queue": '#AA73C2',
     "moodycamel::ConcurrentQueue": '#BA4A00',
     "xenium::michael_scott_queue": '#73C6B6',
         "xenium::ramalhete_queue": '#45B39D',
    "xenium::vyukov_bounded_queue": '#16A085',
                     "AtomicQueue": '#FFFF00',
                    "AtomicQueueB": '#FFFF40',
                    "AtomicQueue2": '#FFFF80',
                   "AtomicQueueB2": '#FFFFBF',
             "OptimistAtomicQueue": '#FF0000',
            "OptimistAtomicQueueB": '#FF4040',
            "OptimistAtomicQueue2": '#FF8080',
           "OptimistAtomicQueueB2": '#FFBFBF'
    }).map((kv, idx) => [kv[0], [kv[1], idx]]));

    function prec0(v) {
        return Highcharts.numberFormat(v, 0);
    }

    function plot_scalability(div, results) {
        const [max_lin, max_log] = $(div).data("ylim").split(";").map(parseFloat);

        const modes = [
            {
                yAxis: { type: 'linear', title: { text: 'throughput, msg/sec (linear scale)' }, max: max_lin, min: 0 },
                // subtitle: {text: 'tap the chart background to switch to logarithmic scale'},
            },
            {
                yAxis: { type: 'logarithmic', title: { text: 'throughput, msg/sec (logarithmic scale)' }, max: max_log, min: 100e3 },
                // subtitle: {text: 'tap the chart background to switch to linear scale'},
            }
        ];
        let mode = 0;

        const series = [];
        for(const [name, stats] of Object.entries(results)) {
            const s = settings[name];
            if(!s)
                continue;
            series.push({
                name: name,
                color: s[0],
                index: s[1],
                type: "column",
                data: stats.map(a => [a[0], a[3]]),
                atomic_queue_stats: stats,
            });
            series.push({
                name: `${name} StdDev`,
                type: 'errorbar',
                index: s[1],
                data: stats.map(a => [a[0], a[3] - a[4], a[3] + a[4]]),
            });
        }

        const tooltips = [];
        const tooltip_formatter = function() {
            const n_threads = this.x;
            const tooltip = tooltips[n_threads];
            if(tooltip)
                return tooltip;

            const data = [];
            for(const p of this.points) {
                const [n_threads, min, max, mean, stdev] = p.series.options.atomic_queue_stats[p.point.index].map(prec0);
                data[p.series.options.index] = {
                    name: p.series.name,
                    color: p.series.color,
                    min: min,
                    max: max,
                    mean: mean,
                    stdev: stdev,
                };
            }
            const tbody = data.map((d) => `<tr><td style="color: ${d.color}">${d.name}: </td><td><strong>${d.mean}</strong></td><td>${d.stdev}</td><td>${d.min}</td><td>${d.max}</td></tr>`).join('\n')
            return tooltips[n_threads] = `
                <span class="tooltip_scalability_title">${n_threads} producers, ${n_threads} consumers</span>
                <table class="tooltip_scalability">
                <thead><tr><th></th><th>mean</th><th>stdev</th><th>min</th><th>max</th></tr></thead>
                <tbody>${tbody}</tbody>
                </table>
                `;
        };

        Highcharts.chart(div, {
            series: series,
            chart: {
                events: {
                    click: function() {
                        const m = modes[mode ^= 1];
                        this.yAxis[0].update(m.yAxis);
                        // this.subtitle.update(m.subtitle);
                    }
                }
            },
            // subtitle: modes[0].subtitle,
            yAxis: modes[0].yAxis,
            xAxis: {
                title: { text: 'number of producers, number of consumers' },
                tickInterval: 1
            },
            tooltip: {
                formatter: tooltip_formatter,
                shared: true,
            },
        });
    }

    const latencyChartOptions = {
        xAxis: {
            categories: Object.keys(settings),
            labels: { rotation: 0 }
        },
        yAxis: {
            min: 0,
            max: 500,
            tickInterval: 100,
            title: { text: 'latency, nanoseconds/round-trip' }
        },
        tooltip: {
            formatter: function() {
                const s = this.series;
                const [min, max, mean, stdev] = s.options.atomic_queue_stats.map(prec0);
                return `<strong style="color: ${s.color}">${s.name}: </strong> mean: ${mean} stdev: ${stdev}</strong> min: ${min} max: ${max}<br/>`;
            }
        },
    };

    const latencyViewOptions = {
        boxplot: function(results, createChartFn) {
            const series = [];
            for(const [name, s] of Object.entries(settings)) {
                let stats = results[name];
                if(!stats)
                    continue;
                const [color, index] = s;
                const [min, max, mean, stdev] = stats;
                const q1 = Math.max(min, mean - stdev);
                const q3 = Math.min(max, mean + stdev);
                series.push({
                    name: name,
                    color: color,
                    fillColor: color,
                    type: 'boxplot',
                    data: [[index, min, q1, mean, q3, max]],
                    atomic_queue_stats: stats,
                });
            }
            return {
                series: series,
                // subtitle: { text: 'tap the chart background to switch to bars' },
                chart: {
                    inverted: true,
                    events: { click: createChartFn.bind(null, "bar") }
                },
            };
        },

        bar: function(results, createChartFn) {
            const series = [];
            for(const [name, s] of Object.entries(settings)) {
                let stats = results[name];
                if(!stats)
                    continue;
                const [color, index] = s;
                const mean = stats[2];
                const stdev = stats[3];
                series.push({
                    name: name,
                    color: color,
                    type: 'bar',
                    data: [[index, mean]],
                    atomic_queue_stats: stats,
                });
                series.push({
                    name: `${name} StdDev`,
                    type: 'errorbar',
                    data: [[index, mean - stdev, mean + stdev]],
                });
            }
            return {
                series: series,
                // subtitle: { text: 'tap the chart background to switch to boxplots' },
                chart: { events: { click: createChartFn.bind(null, "boxplot") } },
            };
        }
    };

    function plot_latency(div, results) {
        function createChart(chartType) {
            const viewOptions = latencyViewOptions[chartType](results, createChart);
            Highcharts.chart(div, $.extend(true, viewOptions, latencyChartOptions));
        };
        createChart("bar");
    };

    $("div.chart").each(function() {
        const id = this.id;
        const plot_fn = id.includes("latency") ? plot_latency : plot_scalability;
        plot_fn(this, atomic_queue_benchmarks[id]);
    });

    $(".view-toggle")
        .html((index, html) => `<svg class="arrow-down-circle" viewBox="0 0 16 16"><path fill-rule="evenodd" d="M1 8a7 7 0 1 0 14 0A7 7 0 0 0 1 8zm15 0A8 8 0 1 1 0 8a8 8 0 0 1 16 0zM8.5 4.5a.5.5 0 0 0-1 0v5.793L5.354 8.146a.5.5 0 1 0-.708.708l3 3a.5.5 0 0 0 .708 0l3-3a.5.5 0 0 0-.708-.708L8.5 10.293V4.5z"/></svg> ${html}`)
        .on("click", function() {
            const toggle = $(this);
            toggle.next().slideToggle("slow");
            toggle.children("svg.arrow-down-circle").each(function() {
                $(this).animate(
                    { hidden: this.hidden ^ 1 },
                    { step: function(f) { $(this).css("transform", `rotate(${-90 * f}deg)`); } }
                );
            });
        });

    $("body").css("visibility", "visible");
});
