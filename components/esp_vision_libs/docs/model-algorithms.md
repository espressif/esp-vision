# Models and inference

Inference uses trained weights to turn inputs into predictions. Classification identifies the content of one region. Detection locates and labels objects. Pose adds body keypoints, OCR reads text, and tracking follows a target selected in a previous frame. The available predictions depend on the model the application supplies and on the input conditions.

## From image to result

| Step | Problem it solves | How it works |
| --- | --- | --- |
| Preprocessing | Camera pixels differ from the input the model expects. | Select an ROI, resize, reorder channels, and normalize as required by the model. Letterboxing preserves aspect ratio with padding. Keep the scale and padding so results can be mapped back to the source image. Use the training-time input convention to avoid incorrect predictions from an otherwise successful inference. |
| Tensors and quantization | The model needs a defined layout and must execute within the available memory. | A tensor has a shape, element type, and quantization metadata. Common affine quantization approximates the real value as `scale × (integer − zero_point)`. Power-of-two quantization describes the scale with an exponent. Quantization can reduce storage and the cost of some operations. Measure speed and accuracy on the intended model and board. |
| Raw inference and task postprocessing | A backend can execute different models whose outputs have different meanings. | The raw interface exchanges tensors and also works for numeric inputs or custom output formats. The typed task interfaces validate compatible model metadata and convert scores, boxes, or sequences into application records. |

[Models and preprocessing](../include/esp_vision_libs/model/model.h) · [Tensor and quantization metadata](../include/esp_vision_libs/model/tensor.h)

## Choose an execution backend

| Backend | How it works | Typical use |
| --- | --- | --- |
| ESP-DL | Load an `.espdl` model exported for the target chip and run its supported operators. Libs provides classification, detection, pose, OCR, and NanoTrack tasks for compatible model tensors. | Use a model from the ESP-DL model zoo or deploy a compatible vision model exported for the board. |
| TensorFlow Lite Micro | Run supported `.tflite` operators through a microcontroller interpreter. Tensors, temporary data, and operator scratch space use a tensor arena. Libs provides raw inference and compatible classification. | Reuse an embedded model or verify the inference pipeline with a small numeric input. Check operator coverage, shapes, and memory as well as the file format. |

Enable the backend in the build and use model metadata to verify its inputs and outputs. The model file accounts for static storage. Runtime budgets also depend on activations, temporary workspace, image buffers, and postprocessing candidates. [ESP-DL](https://github.com/espressif/esp-dl) · [TFLite Micro paper, section 4.4](https://arxiv.org/abs/2010.08678)

## Classification, detection, and pose

| Algorithm or task | How it works | Typical use |
| --- | --- | --- |
| ImageNet-style classification | Score the classes for one image or crop. Optionally normalize scores with softmax and select the top K. The model's label set defines the class meanings. | Identify a cropped part or classify a scene. Use detection when the location of each object matters. |
| ESPDet | Predict candidate boxes and scores from image features. The Libs profile decodes candidates, filters low scores, and maps boxes back to the source image. | Run lightweight detection for selected classes using a model suited to the target chip. |
| Pedestrian detection | Use a pedestrian-specific model and its matching tensor profile to report candidate locations and confidence scores. | Locate or count people in the image. |
| YOLO11 | A compatible detection model produces box candidates and class scores in one forward pass. The Libs YOLO11 profile decodes the corresponding tensors into locations and classes. | Detect multiple objects across the trained model's classes. |
| COCO17 pose | Predict 17 two-dimensional keypoints per person, including shoulders, elbows, wrists, hips, knees, and ankles. Each keypoint has a score, so the application can discard low-confidence points. | Draw a skeleton, estimate joint angles, or analyze motion. Occlusion can lower confidence. The points are in image coordinates. |

Detection and pose use score thresholds to discard weak candidates. Non-maximum suppression (NMS) uses intersection over union (IoU) to measure box overlap, keeping stronger boxes and suppressing highly overlapping candidates. Aggressive suppression can remove nearby objects in crowded scenes. Tune these settings with representative images and a compatible profile. [Classification](../include/esp_vision_libs/task/classification.h) · [Detection](../include/esp_vision_libs/task/detection.h) · [Pose](../include/esp_vision_libs/task/pose.h) · [ESPDet project](https://github.com/espressif/esp-detection)

## OCR and NanoTrack

| Algorithm | How it works | Typical use |
| --- | --- | --- |
| DB text detection | The model predicts a map of where text is likely. DB makes binarization part of training. At inference time, threshold the predictions, filter regions by score, and map their coordinates back to the source image. | Find text regions to crop on labels, packaging, or instrument panels. |
| CTC text recognition | The model scores symbols at successive positions in a text crop. Libs takes the highest score at each position, collapses consecutive repeated tokens, removes blank tokens, and uses the matching dictionary. For example, `A A blank A B` yields `AAB`. | Read batch codes, labels, or identifiers. The dictionary order must match the model. An application can also decode the native output tensors. |
| NanoTrack single-object tracking | Extract a template feature from the initial ROI. On later frames, search near the last location and use the prediction head to compare template and search features and estimate an updated box and score. | Maintain the position of a selected object between detector runs. Reinitialize from a detector if the object is obscured, leaves the search region, or changes appearance. |

An OCR application usually detects text regions, crops or rectifies them, then recognizes the text. NanoTrack uses separate template, search, and head assets and retains target state across frames. [OCR](../include/esp_vision_libs/task/ocr.h) · [NanoTrack](../include/esp_vision_libs/task/tracking.h) · [DB paper](https://arxiv.org/abs/1911.08947) · [CTC paper](https://www.cs.toronto.edu/~graves/icml_2006.pdf)

## Example workflow

At a labeling station, use a classical QR reader for machine-readable labels. For ordinary printed text, use DB to locate a line and CTC to recognize the rectified crop. If the part must first be located, use a detector to bound the OCR search. If the application needs to follow the same part across frames, initialize NanoTrack from that box.

[Component README](../README.md) · [Model inference example](../examples/model_inference/README.md) · [Image processing and classical vision](image-algorithms.md) · [简体中文](model-algorithms.zh_CN.md)
