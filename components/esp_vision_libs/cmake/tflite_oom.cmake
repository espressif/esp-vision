# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0

# Generate narrow checked copies of the pinned Apache-2.0 TFLite Micro sources.
# This avoids editing Component Manager output while making allocator OOMs
# observable by MicroInterpreter::AllocateTensors().
function(evl_configure_tflite_oom libs_dir)
    set(tflite_name espressif__esp-tflite-micro)
    if(TARGET __idf_esp-tflite-micro)
        set(tflite_name esp-tflite-micro)
    endif()
    idf_component_get_property(tflite_dir ${tflite_name} COMPONENT_DIR)
    idf_component_get_property(tflite_target ${tflite_name} COMPONENT_LIB)
    if(NOT tflite_dir OR NOT TARGET ${tflite_target})
        message(FATAL_ERROR "TFLite Micro component target is unavailable for OOM adaptation")
    endif()

    set(output_dir "${CMAKE_CURRENT_BINARY_DIR}/tflite_oom")
    target_include_directories(${tflite_target} PRIVATE "${libs_dir}/cmake")

    macro(evl_tflite_begin relative expected_sha)
        set(original "${tflite_dir}/tensorflow/lite/${relative}")
        file(SHA256 "${original}" actual_sha)
        if(NOT actual_sha STREQUAL "${expected_sha}")
            message(FATAL_ERROR "Unsupported esp-tflite-micro source ${relative}; review OOM adaptation")
        endif()
        file(READ "${original}" source)
        set(generated "${output_dir}/tensorflow/lite/${relative}")
        get_filename_component(generated_parent "${generated}" DIRECTORY)
        file(MAKE_DIRECTORY "${generated_parent}")
    endmacro()

    macro(evl_tflite_replace before after description)
        string(FIND "${source}" "${before}" insertion)
        if(insertion LESS 0)
            message(FATAL_ERROR "TFLite OOM adaptation point missing: ${description}")
        endif()
        string(LENGTH "${before}" before_length)
        math(EXPR tail_start "${insertion} + ${before_length}")
        string(SUBSTRING "${source}" ${tail_start} -1 source_tail)
        string(FIND "${source_tail}" "${before}" duplicate)
        if(NOT duplicate LESS 0)
            message(FATAL_ERROR "TFLite OOM adaptation point is ambiguous: ${description}")
        endif()
        string(REPLACE "${before}" "${after}" source "${source}")
    endmacro()

    macro(evl_tflite_finish)
        file(WRITE "${generated}" "${source}")
        get_target_property(current_sources ${tflite_target} SOURCES)
        set(updated_sources "")
        set(replaced_count 0)
        foreach(source_path IN LISTS current_sources)
            if(source_path STREQUAL "${original}")
                list(APPEND updated_sources "${generated}")
                math(EXPR replaced_count "${replaced_count} + 1")
            else()
                list(APPEND updated_sources "${source_path}")
            endif()
        endforeach()
        if(NOT replaced_count EQUAL 1)
            message(FATAL_ERROR "Expected exactly one TFLite Micro source input for ${original}")
        endif()
        set_property(TARGET ${tflite_target} PROPERTY SOURCES "${updated_sources}")
    endmacro()

    # Each model allocation creates its own private builtin-data allocator.
    # Keep its failure latch there so all consumers use the registry's
    # unmodified MicroAllocator declaration, including native TFLite callers.
    evl_tflite_begin(micro/micro_allocator.cc 73f7eecb3fcdd45629240b9840e715847a053f99318c70b81f5c6c4884a285e6)
    string(PREPEND source "#include \"tflite_oom_state.hpp\"\n")
    evl_tflite_replace(
        [=[  explicit MicroBuiltinDataAllocator(]=]
        [=[  bool arena_allocation_failed = false;

  explicit MicroBuiltinDataAllocator(]=]
        "per-model failure state")
    evl_tflite_replace(
        [=[TfLiteBridgeBuiltinDataAllocator* MicroAllocator::GetBuiltinDataAllocator() {]=]
        [=[bool evl_arena_allocation_failed(MicroAllocator& allocator) {
  const auto* data = static_cast<const MicroBuiltinDataAllocator*>(
      allocator.GetBuiltinDataAllocator());
  return data && data->arena_allocation_failed;
}

TfLiteBridgeBuiltinDataAllocator* MicroAllocator::GetBuiltinDataAllocator() {]=]
        "private failure query")
    evl_tflite_replace(
        [=[MicroMemoryPlanner* CreateMemoryPlanner(]=]
        [=[void MarkArenaAllocationFailed(TfLiteBridgeBuiltinDataAllocator* allocator) {
  if (allocator) {
    static_cast<MicroBuiltinDataAllocator*>(allocator)->arena_allocation_failed = true;
  }
}

MicroMemoryPlanner* CreateMemoryPlanner(]=]
        "private failure recording")
    evl_tflite_replace(
        [=[  uint8_t* data_allocator_buffer =
      persistent_buffer_allocator_->AllocatePersistentBuffer(
          sizeof(MicroBuiltinDataAllocator),
          alignof(MicroBuiltinDataAllocator));
  builtin_data_allocator_ = new (data_allocator_buffer)]=]
        [=[  uint8_t* data_allocator_buffer =
      persistent_buffer_allocator_->AllocatePersistentBuffer(
          sizeof(MicroBuiltinDataAllocator),
          alignof(MicroBuiltinDataAllocator));
  if (data_allocator_buffer == nullptr) {
    MicroPrintf("Failed to allocate memory for builtin data allocator.");
    return nullptr;
  }
  builtin_data_allocator_ = new (data_allocator_buffer)]=]
        "builtin allocator placement-new guard")
    evl_tflite_replace(
        [=[void* MicroAllocator::AllocatePersistentBuffer(size_t bytes) {
  return persistent_buffer_allocator_->AllocatePersistentBuffer(
      bytes, MicroArenaBufferAlignment());
}]=]
        [=[void* MicroAllocator::AllocatePersistentBuffer(size_t bytes) {
  void* buffer = persistent_buffer_allocator_->AllocatePersistentBuffer(
      bytes, MicroArenaBufferAlignment());
  if (model_is_allocating_ && bytes && !buffer) {
    MarkArenaAllocationFailed(builtin_data_allocator_);
  }
  return buffer;
}]=]
        "persistent allocation failure tracking")
    evl_tflite_replace(
        [=[void MicroAllocator::DeallocateTempTfLiteTensor(TfLiteTensor* tensor) {
  TFLITE_DCHECK(tensor != nullptr);]=]
        [=[void MicroAllocator::DeallocateTempTfLiteTensor(TfLiteTensor* tensor) {
  if (tensor == nullptr) {
    return;
  }]=]
        "null-safe temporary tensor cleanup")
    evl_tflite_replace(
        [=[  if (tensor == nullptr) {
    MicroPrintf("Failed to allocate temp. memory for tensor %d, subgraph %d",]=]
        [=[  if (tensor == nullptr) {
    if (model_is_allocating_) {
      MarkArenaAllocationFailed(builtin_data_allocator_);
    }
    MicroPrintf("Failed to allocate temp. memory for tensor %d, subgraph %d",]=]
        "temporary tensor allocation failure tracking")
    evl_tflite_replace(
        [=[  if (PopulateTfLiteTensorFromFlatbuffer(model, tensor, tensor_index,
                                         subgraph_index,
                                         /*allocate_temp=*/true) != kTfLiteOk) {
    MicroPrintf(]=]
        [=[  if (PopulateTfLiteTensorFromFlatbuffer(model, tensor, tensor_index,
                                         subgraph_index,
                                         /*allocate_temp=*/true) != kTfLiteOk) {
    if (model_is_allocating_) {
      MarkArenaAllocationFailed(builtin_data_allocator_);
    }
    MicroPrintf(]=]
        "temporary tensor population failure tracking")
    evl_tflite_replace(
        [=[uint8_t* MicroAllocator::AllocateTempBuffer(size_t size, size_t alignment) {
  return non_persistent_buffer_allocator_->AllocateTemp(size, alignment);
}]=]
        [=[uint8_t* MicroAllocator::AllocateTempBuffer(size_t size, size_t alignment) {
  uint8_t* buffer = non_persistent_buffer_allocator_->AllocateTemp(size, alignment);
  if (model_is_allocating_ && size && !buffer) {
    MarkArenaAllocationFailed(builtin_data_allocator_);
  }
  return buffer;
}]=]
        "temporary buffer allocation failure tracking")
    evl_tflite_replace(
        [=[  *scratch_buffer_handles = reinterpret_cast<ScratchBufferHandle*>(
      persistent_buffer_allocator_->AllocatePersistentBuffer(
          sizeof(ScratchBufferHandle) * handle_count,
          alignof(ScratchBufferHandle)));

  return kTfLiteOk;]=]
        [=[  *scratch_buffer_handles = reinterpret_cast<ScratchBufferHandle*>(
      persistent_buffer_allocator_->AllocatePersistentBuffer(
          sizeof(ScratchBufferHandle) * handle_count,
          alignof(ScratchBufferHandle)));
  if (*scratch_buffer_handles == nullptr) {
    MicroPrintf("Failed to allocate scratch buffer handles.");
    return kTfLiteError;
  }

  return kTfLiteOk;]=]
        "scratch buffer handles allocation check")
    evl_tflite_finish()

    evl_tflite_begin(micro/micro_interpreter.cc b5ff9c9dc0d589b4dca51176b6e38175ba737c951a340836c554e07e884a39ff)
    string(PREPEND source "#include \"tflite_oom_state.hpp\"\n")
    evl_tflite_replace(
        [=[  TF_LITE_ENSURE_STATUS(graph_.PrepareSubgraphs());]=]
        [=[  TF_LITE_ENSURE_STATUS(graph_.PrepareSubgraphs());
  if (evl_arena_allocation_failed(allocator_)) {
    MicroPrintf("Failed to allocate memory while preparing model.");
    initialization_status_ = kTfLiteError;
    return kTfLiteError;
  }]=]
        "post-prepare arena failure check")
    evl_tflite_finish()

    # Registered kernels must turn failed temp tensor allocations into an
    # error before dereferencing them. Optional bias inputs remain optional.
    evl_tflite_begin(micro/kernels/depthwise_conv_common.cc 4156f5c33a9be5882091f03ec0d656b73a8617fb84bcc0bbe54dc0138c15650c)
    evl_tflite_replace(
        [=[  TfLiteTensor* bias =
      micro_context->AllocateTempInputTensor(node, kConvBiasTensor);
  TfLiteTensor* output =]=]
        [=[  TfLiteTensor* bias =
      micro_context->AllocateTempInputTensor(node, kConvBiasTensor);
  if (has_bias) {
    TF_LITE_ENSURE(context, bias != nullptr ||
                               node->inputs->data[kConvBiasTensor] ==
                                   kTfLiteOptionalTensor);
  }
  TfLiteTensor* output =]=]
        "depthwise bias allocation check")
    evl_tflite_replace(
        [=[  if (has_bias) {
    micro_context->DeallocateTempTfLiteTensor(bias);
  }]=]
        [=[  if (bias != nullptr) {
    micro_context->DeallocateTempTfLiteTensor(bias);
  }]=]
        "depthwise optional bias cleanup")
    evl_tflite_finish()

    evl_tflite_begin(micro/kernels/conv_common.cc 8756a28794baf1ed67d2b88f080e5f22318e95d6bfcac10984f8fb3c96a048be)
    evl_tflite_replace(
        [=[  TfLiteTensor* bias =
      micro_context->AllocateTempInputTensor(node, kConvBiasTensor);
  TfLiteTensor* output =]=]
        [=[  TfLiteTensor* bias =
      micro_context->AllocateTempInputTensor(node, kConvBiasTensor);
  if (has_bias) {
    TF_LITE_ENSURE(context, bias != nullptr ||
                               node->inputs->data[kConvBiasTensor] ==
                                   kTfLiteOptionalTensor);
  }
  TfLiteTensor* output =]=]
        "convolution bias allocation check")
    evl_tflite_finish()

    evl_tflite_begin(micro/kernels/transpose_conv.cc fe129878b022e1b22fe96c89a263759982ad5d0e7d2c93804da98b38b459150d)
    evl_tflite_replace(
        [=[    TfLiteTensor* bias =
        micro_context->AllocateTempInputTensor(node, kTransposeConvBiasTensor);
    TfLiteTensor* output =]=]
        [=[    TfLiteTensor* bias =
        micro_context->AllocateTempInputTensor(node, kTransposeConvBiasTensor);
    if (node->inputs->size > kTransposeConvBiasTensor) {
      TF_LITE_ENSURE(context, bias != nullptr ||
                                 node->inputs->data[kTransposeConvBiasTensor] ==
                                     kTfLiteOptionalTensor);
    }
    TfLiteTensor* output =]=]
        "transpose convolution bias allocation check")
    evl_tflite_finish()

    evl_tflite_begin(micro/kernels/esp_nn/fully_connected.cc 46d007270cb3645fbc0de6d306dfff4e34ec51b65fa1bf5ef3a7ff3b27c291e5)
    evl_tflite_replace(
        [=[  TfLiteTensor* bias =
      micro_context->AllocateTempInputTensor(node, kFullyConnectedBiasTensor);
  TfLiteTensor* output = micro_context->AllocateTempOutputTensor(]=]
        [=[  TfLiteTensor* bias =
      micro_context->AllocateTempInputTensor(node, kFullyConnectedBiasTensor);
  TF_LITE_ENSURE(
      context, bias != nullptr ||
                   node->inputs->size <= kFullyConnectedBiasTensor ||
                   node->inputs->data[kFullyConnectedBiasTensor] ==
                       kTfLiteOptionalTensor);
  TfLiteTensor* output = micro_context->AllocateTempOutputTensor(]=]
        "fully connected bias allocation check")
    evl_tflite_finish()

    evl_tflite_begin(micro/kernels/mirror_pad.cc 789434b43123568a2732cb6964e5bd989204ffff8d3b0ea2b6796f2f16824ed1)
    evl_tflite_replace(
        [=[  TfLiteTensor* output_tensor =
      micro_context->AllocateTempOutputTensor(node, 0);

  TF_LITE_ENSURE_EQ(context, NumDimensions(padding_matrix), 2);]=]
        [=[  TfLiteTensor* output_tensor =
      micro_context->AllocateTempOutputTensor(node, 0);
  TF_LITE_ENSURE(context, input_tensor != nullptr);
  TF_LITE_ENSURE(context, padding_matrix != nullptr);
  TF_LITE_ENSURE(context, output_tensor != nullptr);

  TF_LITE_ENSURE_EQ(context, NumDimensions(padding_matrix), 2);]=]
        "mirror pad tensor allocation checks")
    evl_tflite_finish()

    evl_tflite_begin(micro/kernels/reduce_common.cc ebbaadea7d72fa80fdec0c6ce914d4dea2df736d82c641cb647551bc3a8acc26)
    evl_tflite_replace(
        [=[  TfLiteTensor* input = micro_context->AllocateTempInputTensor(node, 0);

  // Outputs Tensor (dtype depends on quantization):]=]
        [=[  TfLiteTensor* input = micro_context->AllocateTempInputTensor(node, 0);
  TF_LITE_ENSURE(context, input != nullptr);

  // Outputs Tensor (dtype depends on quantization):]=]
        "reduce input allocation check")
    evl_tflite_replace(
        [=[    TfLiteTensor* output = micro_context->AllocateTempOutputTensor(node, 0);
    const double real_multiplier =]=]
        [=[    TfLiteTensor* output = micro_context->AllocateTempOutputTensor(node, 0);
    TF_LITE_ENSURE(context, output != nullptr);
    const double real_multiplier =]=]
        "reduce scale output allocation check")
    evl_tflite_replace(
        [=[  TfLiteTensor* axis = micro_context->AllocateTempInputTensor(node, 1);

  op_data->input_zp = input->params.zero_point;]=]
        [=[  TfLiteTensor* axis = micro_context->AllocateTempInputTensor(node, 1);
  TF_LITE_ENSURE(context, input != nullptr);
  TF_LITE_ENSURE(context, output != nullptr);
  TF_LITE_ENSURE(context, axis != nullptr);

  op_data->input_zp = input->params.zero_point;]=]
        "reduce minmax allocation checks")
    evl_tflite_replace(
        [=[  TfLiteTensor* axis = micro_context->AllocateTempInputTensor(node, 1);
  if (input->type == kTfLiteInt8 || input->type == kTfLiteInt16) {]=]
        [=[  TfLiteTensor* axis = micro_context->AllocateTempInputTensor(node, 1);
  TF_LITE_ENSURE(context, input != nullptr);
  TF_LITE_ENSURE(context, output != nullptr);
  TF_LITE_ENSURE(context, axis != nullptr);
  if (input->type == kTfLiteInt8 || input->type == kTfLiteInt16) {]=]
        "reduce mean sum allocation checks")
    evl_tflite_replace(
        [=[  TfLiteTensor* axis = micro_context->AllocateTempInputTensor(node, 1);
  TF_LITE_ENSURE_TYPES_EQ(context, input->type, kTfLiteBool);]=]
        [=[  TfLiteTensor* axis = micro_context->AllocateTempInputTensor(node, 1);
  TF_LITE_ENSURE(context, input != nullptr);
  TF_LITE_ENSURE(context, output != nullptr);
  TF_LITE_ENSURE(context, axis != nullptr);
  TF_LITE_ENSURE_TYPES_EQ(context, input->type, kTfLiteBool);]=]
        "reduce all allocation checks")
    evl_tflite_finish()

    evl_tflite_begin(micro/kernels/split_v.cc 70d32a539a5a0c7cafc5351e2d7f758c9aa87aa71d30941cb523eb511b45944b)
    evl_tflite_replace(
        [=[  TfLiteTensor* axis = micro_context->AllocateTempInputTensor(node, 2);
  TF_LITE_ENSURE_MSG(context, IsConstantTensor(axis),]=]
        [=[  TfLiteTensor* axis = micro_context->AllocateTempInputTensor(node, 2);
  TF_LITE_ENSURE(context, axis != nullptr);
  TF_LITE_ENSURE_MSG(context, IsConstantTensor(axis),]=]
        "split v axis allocation check")
    evl_tflite_finish()

    evl_tflite_begin(micro/kernels/squeeze.cc 37ce2989d3c1757c64366ff1c44b6b500141dca5f525de632dea914ba1b8a4e0)
    evl_tflite_replace(
        [=[  SqueezeContext op_context(context, node);
  const int input_num_dims = NumDimensions(op_context.input);]=]
        [=[  SqueezeContext op_context(context, node);
  TF_LITE_ENSURE(context, op_context.input != nullptr);
  TF_LITE_ENSURE(context, op_context.output != nullptr);
  const int input_num_dims = NumDimensions(op_context.input);]=]
        "squeeze allocation checks")
    evl_tflite_finish()

    evl_tflite_begin(micro/kernels/strided_slice_common.cc 2551682f5dfa2f70f8c97b313efe0df96776a1c3f566812cba044ad34d3559ba)
    evl_tflite_replace(
        [=[    dims = NumDimensions(input);]=]
        [=[    dims = input == nullptr ? 0 : NumDimensions(input);]=]
        "strided slice null-safe dimension setup")
    evl_tflite_replace(
        [=[  StridedSliceContext op_context(context, node);
  TF_LITE_ENSURE_MSG(context, op_context.dims <= kMaxDim,]=]
        [=[  StridedSliceContext op_context(context, node);
  TF_LITE_ENSURE(context, op_context.input != nullptr);
  TF_LITE_ENSURE(context, op_context.begin != nullptr);
  TF_LITE_ENSURE(context, op_context.end != nullptr);
  TF_LITE_ENSURE(context, op_context.strides != nullptr);
  TF_LITE_ENSURE(context, op_context.output != nullptr);
  TF_LITE_ENSURE_MSG(context, op_context.dims <= kMaxDim,]=]
        "strided slice allocation checks")
    evl_tflite_finish()
endfunction()
