# P4X-EYE device-side UVC smoke test

Build with `idf.py --board ESP32_P4X_EYE -B "$OUT" -D CMAKE_PROJECT_INCLUDE="$PWD/tools/tests/vision_uvc/firmware.cmake" build`. Use a separate build directory. The hooks apply only to generated copies. They record under the existing USB lock and print the snapshot after unlocking, on Python `uvc.reset()`.

Run `python_uvc.py` in RAM on the board with the serial console separate from USB video. Start the following command twice on the paired video device while the script runs, leaving one second between captures. The script waits up to 12 seconds for each transition. Only a synthetic JPEG and the device logo are used.

```sh
ffmpeg -f v4l2 -input_format mjpeg -framerate 10 -video_size 320x240 -i "$VIDEO" -frames:v 34 -c:v copy -f null -
python tools/tests/vision_uvc/report.py "$OUT/device.log"
```

The first stream exercises nonblocking JPEG writes. The second uses bound preview and its bounded wait for the previous transfer. Capture the full device log for the report. Each stream must close, release all transfer references and free the application buffer. USB cable removal and mode changes are separate tests. The native host test in `test_uvc_native.py` exercises stale completions, cancellations and bus reset with stubs.

Counters are cumulative during the short test. UVC_STATS lists accepted publications, busy returns, preview retries, wait time, submission time including wait, copy time, transfer starts, rejected starts, time in the USB send function, matching releases, cumulative transfer hold time including send, cancellation callbacks, closes, application buffers freed, active transfer flag and retained application capacity. Times are microseconds. UVC_CALLS records preview flag, width, height, JPEG bytes, calls, successful direct writes, total and maximum Python call time. A publication can replace an older picture before transmission. Transfers may repeat the same picture or send the startup logo. Only compare matching counters.
