/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#pragma once
template <class Resolver>
static TfLiteStatus evl_tflite_register_ops(Resolver *r)
{
    // Convolution / dense
    if (r->AddConv2D() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddDepthwiseConv2D() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddTransposeConv() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddFullyConnected() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddBatchMatMul() != kTfLiteOk) {
        return kTfLiteError;
    }
    // Pooling
    if (r->AddAveragePool2D() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddMaxPool2D() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddL2Pool2D() != kTfLiteOk) {
        return kTfLiteError;
    }
    // Activations
    if (r->AddRelu() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddRelu6() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddLeakyRelu() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddPrelu() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddElu() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddHardSwish() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddLogistic() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddTanh() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddSoftmax() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddLogSoftmax() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddL2Normalization() != kTfLiteOk) {
        return kTfLiteError;
    }
    // Element-wise arithmetic
    if (r->AddAdd() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddAddN() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddSub() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddMul() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddDiv() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddNeg() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddAbs() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddSqrt() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddRsqrt() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddSquare() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddSquaredDifference() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddExp() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddLog() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddFloor() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddCeil() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddRound() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddFloorDiv() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddFloorMod() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddMaximum() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddMinimum() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddCos() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddSin() != kTfLiteOk) {
        return kTfLiteError;
    }
    // Reductions
    if (r->AddMean() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddSum() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddReduceMax() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddReduceMin() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddArgMax() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddArgMin() != kTfLiteOk) {
        return kTfLiteError;
    }
    // Comparison / logical
    if (r->AddEqual() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddNotEqual() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddGreater() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddGreaterEqual() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddLess() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddLessEqual() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddLogicalAnd() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddLogicalOr() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddLogicalNot() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddSelectV2() != kTfLiteOk) {
        return kTfLiteError;
    }
    // Shape / layout
    if (r->AddReshape() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddSqueeze() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddExpandDims() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddShape() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddPack() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddUnpack() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddConcatenation() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddSplit() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddSplitV() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddSlice() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddStridedSlice() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddPad() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddPadV2() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddMirrorPad() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddTranspose() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddGather() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddGatherNd() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddSpaceToDepth() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddDepthToSpace() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddSpaceToBatchNd() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddBatchToSpaceNd() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddReverseV2() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddFill() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddZerosLike() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddBroadcastTo() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddBroadcastArgs() != kTfLiteOk) {
        return kTfLiteError;
    }
    // Resize
    if (r->AddResizeBilinear() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddResizeNearestNeighbor() != kTfLiteOk) {
        return kTfLiteError;
    }
    // Quantization
    if (r->AddQuantize() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddDequantize() != kTfLiteOk) {
        return kTfLiteError;
    }
    if (r->AddCast() != kTfLiteOk) {
        return kTfLiteError;
    }
    // Detection post-processing op (used by some SSD/MobileNet exports)
    if (r->AddDetectionPostprocess() != kTfLiteOk) {
        return kTfLiteError;
    }
    return kTfLiteOk;
}
