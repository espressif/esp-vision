# Native model target tests

Build the `inference` consumer profile from an installed Libs package. The test embeds the repository's face detector and Sine assets. The P4 application runs M1, with ten load-run-unload rounds per backend, the independent quantized Sine oracle and raw detection fingerprints. Compare the face fingerprints with the agreed frozen-candidate reference before accepting M1. The S31 application runs M2, including a budget failure with unchanged owned allocations and three successful fresh-context retries.

For M2, retain the five `NATIVE_MODEL_WORKSPACE` records with status codes `0, 3, 0, 0, 0`, owned PSRAM peaks before and after reservation, and the largest contiguous PSRAM blocks. Each of the four successful reservations must also report `NATIVE_MODEL_WORKSPACE_DUPLICATE status=1` and a `NATIVE_MODEL_WORKSPACE_INFERENCE` record with the owned PSRAM peak and largest free block after inference. Memory values are bytes. The fixture checks duplicate preparation preserves owned allocations and that the reported peaks are nondecreasing within each context.

Verify the application, device and flash layout before using the binary. Record the installed package and both asset digests. Validate the console log with `tools/ci/check_native_target_log.py`, selecting M1 or M2.

Use `--inference-backends espdl` or `--inference-backends tflite` to validate each backend's independent package resolution. The P4 console reports M_ESPDL or M_TFLITE for these profiles. M1 requires both backends.
