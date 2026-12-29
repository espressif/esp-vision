# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""On-device model ownership, quantization, callbacks, and VFS tracker checks."""

import gc
import image
import os
import struct
import time
import tflite
import espdl


MODEL_DIR = globals().get("VISION_TEST_MODEL_DIR", "/flash/models")
WORK_DIR = globals().get("VISION_TEST_WORK_DIR", "/flash/vision-libs-tests")
SINE_MODEL = MODEL_DIR + "/sine.tflite"
PERSON_MODEL = MODEL_DIR + "/person.tflite"
PEDESTRIAN_MODEL = MODEL_DIR + "/pedestrian.espdl"


def check(condition, label):
    if not condition:
        raise AssertionError(label)


def elements(shape):
    count = 1
    for dimension in shape:
        count *= dimension
    return count


def first_value(array):
    try:
        return array.reshape((1,))[0]
    except (AttributeError, ValueError):
        return array[0]


def fill_quantized_zero(zero_point):
    def fill(buffer, shape, dtype):
        count = elements(shape)
        if dtype == ord("f"):
            for index in range(count):
                struct.pack_into("<f", buffer, index * 4, 0.0)
        elif dtype == ord("b"):
            for index in range(count):
                buffer[index] = zero_point & 255
        elif dtype == ord("B"):
            for index in range(count):
                buffer[index] = zero_point
        elif dtype == ord("h"):
            for index in range(count):
                struct.pack_into("<h", buffer, index * 2, zero_point)
        elif dtype == ord("H"):
            for index in range(count):
                struct.pack_into("<H", buffer, index * 2, zero_point)
        else:
            raise ValueError("unexpected TFLite input dtype")
    return fill


def write_bytes(path, data):
    stream = open(path, "wb")
    try:
        stream.write(data)
    finally:
        stream.close()


def test_tflite_callbacks_and_quantization():
    from ulab import numpy as np

    sine = tflite.Model(SINE_MODEL)
    check(sine.len == 2488 and sine.ram > 0, "TFLite model and arena ownership metadata")
    check(len(sine.input_shape) == 1 and len(sine.output_shape) == 1,
          "TFLite scalar model input/output shapes")
    writer_calls = []

    def nested_writer(buffer, shape, dtype):
        writer_calls.append((tuple(shape), dtype, len(buffer)))
        fill_quantized_zero(sine.input_zero_point[0])(buffer, shape, dtype)

    nested_inputs = [nested_writer]
    nested_result = []
    nested_active = [False]

    def default_postprocess(model, inputs, outputs):
        check(model is sine and inputs is nested_inputs, "default postprocess receives model and original inputs")
        check(len(outputs) == 1, "default postprocess receives all raw output tensors")
        if not nested_active[0]:
            nested_active[0] = True
            zero_input = fill_quantized_zero(model.input_zero_point[0])
            nested_result.append(model.predict([zero_input], callback=lambda _m, _i, values: first_value(values[0])))
        return ("default", first_value(outputs[0]))

    sine.deinit()
    sine = tflite.Model(SINE_MODEL, postprocess=default_postprocess)
    nested_inputs = [nested_writer]
    processed = sine.predict(nested_inputs)
    check(processed[0] == "default" and len(writer_calls) == 1,
          "callable input runs and default postprocess runs around native inference")
    check(len(nested_result) == 1, "input and postprocess callbacks can reenter outside native model execution")
    output_scale = float(sine.output_scale[0])
    output_zero_point = int(sine.output_zero_point[0])
    check(output_scale > 0, "TFLite sine output quantization scale is positive")
    sine_zero = (float(nested_result[0]) - output_zero_point) * output_scale
    check(abs(sine_zero) <= max(output_scale * 2, 0.05),
          "TFLite quantized output dequantizes near sine(0)")
    check(processed[1] == nested_result[0], "TFLite default postprocess receives raw model output")

    override_calls = []

    def override_postprocess(model, inputs, outputs):
        override_calls.append((model is sine, inputs[0] is nested_writer, len(outputs)))
        return ("override", first_value(outputs[0]))

    overridden = sine.predict(nested_inputs, callback=override_postprocess)
    check(overridden[0] == "override" and len(override_calls) == 1,
          "one-shot callback overrides the model default")

    sentinel = RuntimeError("s3-tflite-postprocess-sentinel")

    def fail_postprocess(_model, _inputs, _outputs):
        raise sentinel

    try:
        sine.predict(nested_inputs, callback=fail_postprocess)
    except RuntimeError as error:
        check(error is sentinel, "postprocess rethrows the original Python exception")
    else:
        raise AssertionError("TFLite postprocess exception was swallowed")
    check(sine.predict(nested_inputs)[0] == "default", "TFLite remains usable after callback exception")
    sine.deinit()
    sine.deinit()

    person = tflite.Model(PERSON_MODEL)
    check(person.ram > 0 and person.input_scale[0] > 0,
          "TFLite quantization metadata has a positive scale")
    metadata = (person.input_shape[0], person.input_dtype[0],
                person.input_scale[0], person.input_zero_point[0],
                person.output_shape[0], person.output_dtype[0],
                person.output_scale[0], person.output_zero_point[0])
    raw_output = person.predict([fill_quantized_zero(person.input_zero_point[0])])[0]
    raw_flat = raw_output.reshape((elements(person.output_shape[0]),))
    array_input = np.zeros(elements(person.input_shape[0]))
    array_output = person.predict([array_input])[0].reshape((elements(person.output_shape[0]),))
    check(len(raw_flat) == len(array_output) == elements(person.output_shape[0]),
          "quantized TFLite output shape matches model metadata")
    for index in range(len(raw_flat)):
        check(raw_flat[index] == array_output[index],
              "ndarray float-zero and raw quantized-zero inputs produce identical tensors")
    person.deinit()
    return (metadata, len(raw_flat), tuple(raw_flat[i] for i in range(len(raw_flat))))


def test_espdl_model_lifecycle_and_outputs(directory):
    bad_path = directory + "/bad-model.espdl"
    write_bytes(bad_path, b"not an ESP-DL model")
    malformed_failed = False
    try:
        espdl.Model(bad_path)
    except ValueError:
        malformed_failed = True
    check(malformed_failed, "malformed ESP-DL model fails through the Python API")
    os.remove(bad_path)

    model = espdl.Model(PEDESTRIAN_MODEL, mean=0, std=255, letterbox=False)
    inputs = model.inputs()
    outputs = model.outputs()
    check(len(inputs) > 0 and len(outputs) > 0, "ESP-DL input and output tensor metadata")
    sample = image.Image(320, 240, image.RGB565)
    sample.clear()
    raw = model.predict(sample)
    check(len(raw) == len(outputs), "ESP-DL prediction returns every output tensor")
    for name, metadata in outputs.items():
        check(name in raw, "ESP-DL output tensor names match metadata")
        item = raw[name]
        check(len(metadata) == 4 and len(item) == 5, "ESP-DL typed metadata and result tuples")
        check(item[0] == metadata[0] and item[1] == metadata[1] and item[2] == metadata[2] and
              item[3] == metadata[3], "ESP-DL result preserves shape, dtype, and exponent")
        item_bytes = len(item[4])
        check(item_bytes > 0, "ESP-DL raw output data is present")
    model.deinit()
    model.deinit()
    inactive_failed = False
    try:
        model.outputs()
    except OSError:
        inactive_failed = True
    check(inactive_failed, "deinitialized ESP-DL model rejects method calls")

    detector = espdl.PedestrianDetect(PEDESTRIAN_MODEL)
    check(detector.set_thresholds(score=0.5, nms=0.4) is detector,
          "ESP-DL threshold setter returns the same wrapper")
    detections = detector.detect(sample)
    for detection in detections:
        check(len(detection) == 6, "ESP-DL detection result tuple fields")
    detector.deinit()
    detector.deinit()
    return (tuple(sorted(inputs.keys())), tuple(sorted(outputs.keys())),
            len(raw), len(detections))


def test_nanotrack_vfs_template_lifetime():
    previous_directory = os.getcwd()
    template = "template.espdl"
    search = MODEL_DIR + "/search.espdl"
    head = MODEL_DIR + "/head.espdl"
    os.chdir(MODEL_DIR)
    try:
        missing = espdl.NanoTrack("s3-missing-template.espdl", search, head)
        frame = image.Image(320, 240, image.RGB565)
        missing_failed = False
        try:
            missing.init(frame, (40, 40, 80, 80))
        except OSError:
            missing_failed = True
        check(missing_failed, "constructor defers template VFS reads until init")
        missing.deinit()

        tracker = espdl.NanoTrack(template, search, head)
        not_ready_failed = False
        try:
            tracker.track(frame)
        except OSError:
            not_ready_failed = True
        check(not_ready_failed, "NanoTrack requires init before track")
        invalid_roi_failed = False
        try:
            tracker.init(frame, (0, 0, 1, 1))
        except ValueError:
            invalid_roi_failed = True
        check(invalid_roi_failed, "invalid ROI is rejected before model activation")

        roi = (40, 40, 80, 80)
        tracker.init(frame, roi)
        del frame
        gc.collect()
        moved = image.Image(320, 240, image.RGB565)
        result = tracker.track(moved)
        check(result is None or len(result) == 5, "NanoTrack survives input deletion and GC")
        tracker.init(moved, roi)
        result = tracker.track(moved)
        check(result is None or len(result) == 5, "NanoTrack can reinitialize using its VFS template path")
        tracker.deinit()
        tracker.deinit()
        inactive_failed = False
        try:
            tracker.track(moved)
        except OSError:
            inactive_failed = True
        check(inactive_failed, "deinitialized NanoTrack rejects updates")

        absolute = espdl.NanoTrack(MODEL_DIR + "/template.espdl", search, head)
        absolute.init(moved, roi)
        absolute.deinit()
        return (result is not None, missing_failed, invalid_roi_failed, True)
    finally:
        os.chdir(previous_directory)


def main():
    try:
        os.stat(WORK_DIR)
    except OSError:
        os.mkdir(WORK_DIR)
    directory = WORK_DIR + "/inference-" + str(time.ticks_ms())
    os.mkdir(directory)
    try:
        tflite_result = test_tflite_callbacks_and_quantization()
        espdl_result = test_espdl_model_lifecycle_and_outputs(directory)
        tracker_result = test_nanotrack_vfs_template_lifetime()
    finally:
        try:
            os.rmdir(directory)
        except OSError:
            pass
    print("S3_INFERENCE_GOLDEN=" + repr((tflite_result, espdl_result, tracker_result)))
    print("S3_INFERENCE_PASS")


main()
