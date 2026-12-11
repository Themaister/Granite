#!/bin/bash

# Hacked together port of the FFX shader.
# I don't trust DXC SPIR-V output implicitly.

set -e

dxc -Fo prepare_shadow_mask.dxil prepare_shadow_mask_d3d12.hlsl -Tcs_6_5 -enable-16bit-types
dxc -Fo tile_classification.dxil tile_classification_d3d12.hlsl -Tcs_6_5 -enable-16bit-types
dxc -Fo filter_soft_shadows_pass0.dxil filter_soft_shadows_pass_d3d12.hlsl -Tcs_6_5 -enable-16bit-types -E Pass0
dxc -Fo filter_soft_shadows_pass1.dxil filter_soft_shadows_pass_d3d12.hlsl -Tcs_6_5 -enable-16bit-types -E Pass1
dxc -Fo filter_soft_shadows_pass2.dxil filter_soft_shadows_pass_d3d12.hlsl -Tcs_6_5 -enable-16bit-types -E Pass2

dxil_spirv_opts="--ssbo-srv --ssbo-uav --validate"

dxil-spirv --output prepare_shadow_mask.spv prepare_shadow_mask.dxil $dxil_spirv_opts
dxil-spirv --output tile_classification.spv tile_classification.dxil $dxil_spirv_opts
dxil-spirv --output filter_soft_shadows_pass0.spv filter_soft_shadows_pass0.dxil $dxil_spirv_opts
dxil-spirv --output filter_soft_shadows_pass1.spv filter_soft_shadows_pass1.dxil $dxil_spirv_opts
dxil-spirv --output filter_soft_shadows_pass2.spv filter_soft_shadows_pass2.dxil $dxil_spirv_opts
