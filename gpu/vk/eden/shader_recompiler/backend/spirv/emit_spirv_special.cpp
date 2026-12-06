// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2021 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <utility>
#include <vector>

#include "shader_recompiler/backend/spirv/emit_spirv.h"
#include "shader_recompiler/backend/spirv/emit_spirv_instructions.h"
#include "shader_recompiler/backend/spirv/spirv_emit_context.h"

namespace Shader::Backend::SPIRV {
namespace {
void ConvertDepthMode(EmitContext& ctx) {
    const Id type{ctx.F32[1]};
    const Id position{ctx.OpLoad(ctx.F32[4], ctx.output_position)};
    const Id z{ctx.OpCompositeExtract(type, position, 2u)};
    const Id w{ctx.OpCompositeExtract(type, position, 3u)};
    const Id screen_depth{ctx.OpFMul(type, ctx.OpFAdd(type, z, w), ctx.Constant(type, 0.5f))};
    const Id vector{ctx.OpCompositeInsert(ctx.F32[4], screen_depth, position, 2u)};
    ctx.OpStore(ctx.output_position, vector);
}

/// Output variable and the unscaled value it held before ScaleNoPerspectiveOutputs.
using ScaledOutputs = std::vector<std::pair<Id, Id>>;

/// Write screen-linear generic outputs times Position.w (see RuntimeInfo::noperspective_outputs).
/// Returns the unscaled values so a geometry shader can restore them after EmitVertex.
ScaledOutputs ScaleNoPerspectiveOutputs(EmitContext& ctx) {
    ScaledOutputs saved;
    if (ctx.runtime_info.noperspective_outputs.none() || !Sirit::ValidId(ctx.output_position)) {
        return saved;
    }
    const Id position{ctx.OpLoad(ctx.F32[4], ctx.output_position)};
    const Id w{ctx.OpCompositeExtract(ctx.F32[1], position, 3u)};
    for (size_t index = 0; index < ctx.output_generics.size(); ++index) {
        if (!ctx.runtime_info.noperspective_outputs.test(index)) {
            continue;
        }
        Id last{};
        for (const GenericElementInfo& element : ctx.output_generics[index]) {
            if (!Sirit::ValidId(element.id) || element.id.value == last.value ||
                element.num_components == 0) {
                continue;
            }
            last = element.id;
            const Id type{ctx.F32[element.num_components]};
            const Id value{ctx.OpLoad(type, element.id)};
            const Id scaled{element.num_components == 1 ? ctx.OpFMul(type, value, w)
                                                        : ctx.OpVectorTimesScalar(type, value, w)};
            ctx.OpStore(element.id, scaled);
            saved.emplace_back(element.id, value);
        }
    }
    return saved;
}

/// A geometry shader keeps its outputs between EmitVertex calls: restore the unscaled values.
void RestoreNoPerspectiveOutputs(EmitContext& ctx, const ScaledOutputs& saved) {
    for (const auto& [id, value] : saved) {
        ctx.OpStore(id, value);
    }
}

/// (hookshot) RuntimeInfo::capture_position: the position as the stage leaves it, stored at the pushed address's slot for
/// this vertex (CAPTURE_PUSH_OFFSET), when the address is not 0 and the slot below the pushed count. What is drawn is not
/// changed: the store is the stage's last act, and reads only what it wrote
void CapturePosition(EmitContext& ctx) {
    const auto push = [&](Id type, u32 member) {
        const Id pointer{ctx.TypePointer(spv::StorageClass::PushConstant, type)};
        return ctx.OpLoad(type, ctx.OpAccessChain(pointer, ctx.rescaling_push_constants, ctx.Const(member)));
    };
    const Id word{push(ctx.U64, ctx.capture_address_member_index)};
    const Id first{push(ctx.U32[1], ctx.capture_first_member_index)};
    const Id count{push(ctx.U32[1], ctx.capture_count_member_index)};
    const Id own{ctx.OpISub(ctx.U32[1], ctx.OpLoad(ctx.U32[1], ctx.capture_vertex_index), first)};
    const Id zero{ctx.Constant(ctx.U64, u64{0})};
    Id address{word};
    Id slot{own};
    Id wanted{};
    if (ctx.wants_capture_instances) {
        // (vk_fg_blended.h fgbm_capture_slot: the address in the word's low 48 bits, the copy's span above them; a span of 0, every
        // single-instance draw, stores at the vertex's own slot as the code below always did)
        address = ctx.OpBitwiseAnd(ctx.U64, word, ctx.Constant(ctx.U64, u64{0xffffffffffffull}));
        const Id span{ctx.OpUConvert(ctx.U32[1], ctx.OpShiftRightLogical(ctx.U64, word, ctx.Const(48u)))};
        const Id copy{ctx.profile.support_vertex_instance_id
                          ? ctx.OpLoad(ctx.U32[1], ctx.instance_id)
                          : ctx.OpISub(ctx.U32[1], ctx.OpLoad(ctx.U32[1], ctx.instance_index), ctx.OpLoad(ctx.U32[1], ctx.base_instance))};
        slot = ctx.OpIAdd(ctx.U32[1], own, ctx.OpIMul(ctx.U32[1], span, copy));
        const Id inside{ctx.OpLogicalOr(ctx.U1, ctx.OpIEqual(ctx.U1, span, ctx.Const(0u)), ctx.OpULessThan(ctx.U1, own, span))};
        wanted = ctx.OpLogicalAnd(ctx.U1, ctx.OpINotEqual(ctx.U1, address, zero),
                                  ctx.OpLogicalAnd(ctx.U1, inside, ctx.OpULessThan(ctx.U1, slot, count)));
    } else {
        wanted = ctx.OpLogicalAnd(ctx.U1, ctx.OpINotEqual(ctx.U1, address, zero), ctx.OpULessThan(ctx.U1, slot, count));
    }
    const Id store_label{ctx.OpLabel()};
    const Id end_label{ctx.OpLabel()};
    ctx.OpSelectionMerge(end_label, spv::SelectionControlMask::MaskNone);
    ctx.OpBranchConditional(wanted, store_label, end_label);
    ctx.AddLabel(store_label);
    const Id offset{ctx.OpIMul(ctx.U64, ctx.OpUConvert(ctx.U64, slot), ctx.Constant(ctx.U64, u64{16}))};
    const Id at{ctx.OpIAdd(ctx.U64, address, offset)};
    const Id position{ctx.OpLoad(ctx.F32[4], ctx.output_position)};
    ctx.OpStore(ctx.OpConvertUToPtr(ctx.capture_pointer, at), position, spv::MemoryAccessMask::Aligned, 16U);
    ctx.OpBranch(end_label);
    ctx.AddLabel(end_label);
}

void SetFixedPipelinePointSize(EmitContext& ctx) {
    if (ctx.runtime_info.fixed_state_point_size) {
        const float point_size{*ctx.runtime_info.fixed_state_point_size};
        ctx.OpStore(ctx.output_point_size, ctx.Const(point_size));
    }
}

Id DefaultVarying(EmitContext& ctx, u32 num_components, u32 element, Id zero, Id one,
                  Id default_vector) {
    switch (num_components) {
    case 1:
        return element == 3 ? one : zero;
    case 2:
        return ctx.ConstantComposite(ctx.F32[2], zero, element + 1 == 3 ? one : zero);
    case 3:
        return ctx.ConstantComposite(ctx.F32[3], zero, zero, element + 2 == 3 ? one : zero);
    case 4:
        return default_vector;
    }
    throw InvalidArgument("Bad element");
}

Id ComparisonFunction(EmitContext& ctx, CompareFunction comparison, Id operand_1, Id operand_2) {
    switch (comparison) {
    case CompareFunction::Never:
        return ctx.false_value;
    case CompareFunction::Less:
        return ctx.OpFOrdLessThan(ctx.U1, operand_1, operand_2);
    case CompareFunction::Equal:
        return ctx.OpFOrdEqual(ctx.U1, operand_1, operand_2);
    case CompareFunction::LessThanEqual:
        return ctx.OpFOrdLessThanEqual(ctx.U1, operand_1, operand_2);
    case CompareFunction::Greater:
        return ctx.OpFOrdGreaterThan(ctx.U1, operand_1, operand_2);
    case CompareFunction::NotEqual:
        return ctx.OpFOrdNotEqual(ctx.U1, operand_1, operand_2);
    case CompareFunction::GreaterThanEqual:
        return ctx.OpFOrdGreaterThanEqual(ctx.U1, operand_1, operand_2);
    case CompareFunction::Always:
        return ctx.true_value;
    }
    throw InvalidArgument("Comparison function {}", comparison);
}

void AlphaTest(EmitContext& ctx) {
    if (!ctx.runtime_info.alpha_test_func) {
        return;
    }
    const auto comparison{*ctx.runtime_info.alpha_test_func};
    if (comparison == CompareFunction::Always) {
        return;
    }
    if (!Sirit::ValidId(ctx.frag_color[0])) {
        return;
    }

    const Id type{ctx.F32[1]};
    const Id rt0_color{ctx.OpLoad(ctx.F32[4], ctx.frag_color[0])};
    const Id alpha{ctx.OpCompositeExtract(type, rt0_color, 3u)};

    const Id true_label{ctx.OpLabel()};
    const Id discard_label{ctx.OpLabel()};
    const Id alpha_reference{ctx.Const(ctx.runtime_info.alpha_test_reference)};
    const Id condition{ComparisonFunction(ctx, comparison, alpha, alpha_reference)};

    ctx.OpSelectionMerge(true_label, spv::SelectionControlMask::MaskNone);
    ctx.OpBranchConditional(condition, true_label, discard_label);
    ctx.AddLabel(discard_label);
    ctx.OpKill();
    ctx.AddLabel(true_label);
}
} // Anonymous namespace

void EmitPrologue(EmitContext& ctx) {
    if (ctx.stage == Stage::Fragment && ctx.runtime_info.dual_source_blend) {
        // Initialize dual-source blending outputs - prevents MoltenVK crash.
        const Id zero{ctx.Const(0.0f)};
        const Id one{ctx.Const(1.0f)};
        const Id default_color{ctx.ConstantComposite(ctx.F32[4], zero, zero, zero, one)};
        for (u32 i = 0; i < 2; ++i) {
            if (Sirit::ValidId(ctx.frag_color[i])) {
                ctx.OpStore(ctx.frag_color[i], default_color);
            }
        }
    }
    if (ctx.stage == Stage::VertexB) {
        const Id zero{ctx.Const(0.0f)};
        const Id one{ctx.Const(1.0f)};
        const Id default_vector{ctx.ConstantComposite(ctx.F32[4], zero, zero, zero, one)};
        ctx.OpStore(ctx.output_position, default_vector);
        for (const auto& info : ctx.output_generics) {
            if (info[0].num_components == 0) {
                continue;
            }
            u32 element{0};
            while (element < 4) {
                const auto& element_info{info[element]};
                const u32 num{element_info.num_components};
                const Id value{DefaultVarying(ctx, num, element, zero, one, default_vector)};
                ctx.OpStore(element_info.id, value);
                element += num;
            }
        }

        if (Sirit::ValidId(ctx.clip_distances)) {
            for (u32 i = 0; i < ctx.profile.max_user_clip_distances; ++i) {
                const Id idx = ctx.Const(i);
                const Id element = ctx.OpAccessChain(ctx.output_f32, ctx.clip_distances, idx);
                ctx.OpStore(element, ctx.Const(0.0f));
            }
        }
    }
    if (ctx.stage == Stage::VertexB || ctx.stage == Stage::Geometry) {
        SetFixedPipelinePointSize(ctx);
    }
    if (ctx.stage == Stage::Task || ctx.stage == Stage::Mesh) {
        EmitMeshPrologue(ctx);
    }
}

void EmitEpilogue(EmitContext& ctx) {
    if (ctx.stage == Stage::Task || ctx.stage == Stage::Mesh) {
        EmitMeshEpilogue(ctx);
        return;
    }
    if (ctx.stage == Stage::VertexB && ctx.runtime_info.convert_depth_mode &&
        !ctx.profile.support_native_ndc) {
        ConvertDepthMode(ctx);
    }
    if (ctx.stage == Stage::VertexB || ctx.stage == Stage::TessellationEval) {
        ScaleNoPerspectiveOutputs(ctx);
    }
    if (ctx.stage == Stage::VertexB && ctx.wants_capture) {   // (after the depth's conversion: the position as drawn)
        CapturePosition(ctx);
    }
    if (ctx.stage == Stage::Fragment) {
        AlphaTest(ctx);
    }
}

void EmitEmitVertex(EmitContext& ctx, const IR::Value& stream) {
    if (ctx.runtime_info.convert_depth_mode && !ctx.profile.support_native_ndc) {
        ConvertDepthMode(ctx);
    }
    const ScaledOutputs scaled{ScaleNoPerspectiveOutputs(ctx)};
    if (!ctx.profile.support_geometry_streams) {
        throw NotImplementedException("Geometry streams");
    } else if (stream.IsImmediate()) {
        ctx.OpEmitStreamVertex(ctx.Def(stream));
    } else {
        LOG_WARNING(Shader_SPIRV, "Stream is not immediate");
        ctx.OpEmitStreamVertex(ctx.u32_zero_value);
    }
    // Restore fixed pipeline point size after emitting the vertex
    SetFixedPipelinePointSize(ctx);
    RestoreNoPerspectiveOutputs(ctx, scaled);
}

void EmitEndPrimitive(EmitContext& ctx, const IR::Value& stream) {
    if (!ctx.profile.support_geometry_streams) {
        throw NotImplementedException("Geometry streams");
    } else if (stream.IsImmediate()) {
        ctx.OpEndStreamPrimitive(ctx.Def(stream));
    } else {
        LOG_WARNING(Shader_SPIRV, "Stream is not immediate");
        ctx.OpEndStreamPrimitive(ctx.u32_zero_value);
    }
}

} // namespace Shader::Backend::SPIRV
