# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Compare scalar quantization and histogram-derived values on real firmware."""
import image
import json


samples = (-257, -256, -129, -128, -1, 0, 1, 2, 7, 15, 16, 31, 63, 64,
           100, 127, 128, 129, 254, 255, 256, 257)
spaces = ("binary", "grayscale", "rgb", "lab", "yuv")
result = {}
for source in spaces:
    for destination in spaces:
        if source == destination:
            continue
        name = source + "_to_" + destination
        convert = getattr(image, name)
        values = []
        for index, value in enumerate(samples):
            if source in ("binary", "grayscale"):
                values.append(convert(value))
            else:
                triple = (value, samples[(index + 7) % len(samples)], samples[(index + 13) % len(samples)])
                converted = convert(triple)
                assert converted == convert(*triple), name + " tuple/positional alias"
                values.append(converted)
        result[name] = values


fields = ("mean", "median", "mode", "stdev", "min", "max", "lq", "uq")
for name, pixel_format in (("binary", image.BINARY), ("gray", image.GRAYSCALE), ("rgb", image.RGB565)):
    frame = image.Image(8, 8, pixel_format)
    for y in range(8):
        for x in range(8):
            v = (x * 37 + y * 19) & 255
            pixel = (v, (v + 70) & 255, (v * 3) & 255) if name == "rgb" else (v & 1 if name == "binary" else v)
            frame.set_pixel(x, y, pixel)
    for bins in (2, 17, 64):
        histogram = frame.get_histogram(bins=bins)
        statistics = histogram.get_statistics()
        prefixes = ("l_", "a_", "b_") if name == "rgb" else ("",)
        values = [getattr(statistics, prefix + field)() for prefix in prefixes for field in fields]
        for fraction in (0.0, 0.25, 0.5, 0.75, 1.0):
            percentile = histogram.get_percentile(fraction)
            values.append((percentile.l_value(), percentile.a_value(), percentile.b_value()) if name == "rgb" else percentile.value())
        threshold = histogram.get_threshold()
        values.append((threshold.l_value(), threshold.a_value(), threshold.b_value()) if name == "rgb" else threshold.value())
        result["hist_" + name + "_" + str(bins)] = values

print("S3_COLOR_HISTOGRAM_GOLDEN=" + json.dumps(result))
print("S3_COLOR_HISTOGRAM_PASS")
