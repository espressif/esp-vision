# ESP Vision Libs target tests

Use the external component consumer with the `target` profile. It builds this app from the exact installed Libs archive, places the compile and installation fingerprints in `candidate-installation.json`, and leaves flash layout selection to the board operator.

The P4 build runs L1 and L2. S3 and S31 run L1. L2 additionally requires board PSRAM and enables traditional features, barcode and PNG decoding. Before flashing, verify that the chip, console, flash capacity, bootloader and existing partition layout match the test build. Record the board, app digest and console log.

Validate the log with the following command. Omit L2 for the S3 and S31 builds.

```sh
python3 tools/ci/check_native_target_log.py console.log --cases L1 L2 --junit native-target.xml
```
