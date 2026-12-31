#include "vulkan/draw/custom_state.h"
#include <initializer_list>
#include <iostream>

using namespace ef;
using ef::vk::CustomState;
#define CHECK(x) do {if (!(x)) {std::cerr<<"line "<<__LINE__<<": "<<#x<<"\n";return 1;}} while (0)

namespace {
using States=std::vector<std::pair<std::string,std::string>>;
// The description keeps pointing at the states that the script leaves alone.
struct Result {
    bool ok{};
    CustomState state;
    VkPipelineRasterizationStateCreateInfo rs{};
    VkPipelineInputAssemblyStateCreateInfo ia{};
    VkPipelineDepthStencilStateCreateInfo ds{};
    VkPipelineMultisampleStateCreateInfo ms{};
    VkPipelineColorBlendAttachmentState color[2]{};
    VkPipelineColorBlendStateCreateInfo cb{};
    VkRect2D scissor{{1,2},{3,4}};
    VkPipelineViewportStateCreateInfo vp{};
    VkPipelineDynamicStateCreateInfo dy{};
    VkGraphicsPipelineCreateInfo info{};
};
struct Case {
    std::vector<VkDynamicState> dynamic;
    VkPhysicalDeviceFeatures features{};
    bool present{},bias{};
    Case() {features.independentBlend=features.depthClamp=features.fillModeNonSolid=features.depthBiasClamp=VK_TRUE;}
    // A game pipeline with two blended colour targets and a depth test.
    std::shared_ptr<Result> operator()(States states) const {
        auto r=std::make_shared<Result>();
        auto &[ok,state,rs,ia,ds,ms,color,cb,scissor,vp,dy,info]=*r;
        rs.cullMode=VK_CULL_MODE_BACK_BIT;rs.depthClampEnable=VK_TRUE;
        if (bias) {rs.depthBiasEnable=VK_TRUE;rs.depthBiasConstantFactor=7;rs.depthBiasSlopeFactor=3;}
        ia.topology=VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        ds.depthTestEnable=ds.depthWriteEnable=VK_TRUE;ds.depthCompareOp=VK_COMPARE_OP_GREATER;
        ms.rasterizationSamples=VK_SAMPLE_COUNT_1_BIT;
        for (auto &c:color) {
            c.colorWriteMask=15;c.blendEnable=VK_TRUE;
            c.srcColorBlendFactor=VK_BLEND_FACTOR_SRC_ALPHA;c.dstColorBlendFactor=VK_BLEND_FACTOR_ONE;
        }
        cb.attachmentCount=2;cb.pAttachments=color;cb.blendConstants[0]=.5f;
        vp.viewportCount=vp.scissorCount=1;vp.pScissors=&scissor;
        dy.dynamicStateCount=u32(dynamic.size());dy.pDynamicStates=dynamic.data();
        info.pRasterizationState=&rs;info.pInputAssemblyState=&ia;info.pDepthStencilState=&ds;info.pMultisampleState=&ms;
        info.pColorBlendState=&cb;info.pViewportState=&vp;info.pDynamicState=&dy;
        GraphicsPass pass;
        pass.states=std::move(states);
        ok=state.apply(info,pass,{},features,present);
        return r;
    }
};
}

int main() {
    const Case game;
    auto rejects=[](const Case &c,const char *key,const char *value) {
        const auto r=c({{key,value}});
        return !r->ok && r->state.rejected==key;
    };
    // One entry for every target, then the one that overrides it. The
    // order in the file does not matter.
    auto r=game({{"blend[1]","rev_subtract src_alpha_sat inv_blend_factor"},{"blend","d3d11_blend_op_add one zero"},
                 {"alpha","max dest_alpha inv_src_color"},{"mask[1]","0xc"},{"mask","7"}});
    CHECK(r->ok);
    const auto *a=r->info.pColorBlendState->pAttachments;
    CHECK(a[0].colorBlendOp==VK_BLEND_OP_ADD && a[0].srcColorBlendFactor==VK_BLEND_FACTOR_ONE && a[0].colorWriteMask==7);
    CHECK(a[1].colorBlendOp==VK_BLEND_OP_REVERSE_SUBTRACT && a[1].srcColorBlendFactor==VK_BLEND_FACTOR_SRC_ALPHA_SATURATE &&
          a[1].dstColorBlendFactor==VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_COLOR && a[1].colorWriteMask==12);
    for (int i=0;i<2;++i) CHECK(a[i].alphaBlendOp==VK_BLEND_OP_MAX && a[i].srcAlphaBlendFactor==VK_BLEND_FACTOR_DST_ALPHA &&
                                a[i].dstAlphaBlendFactor==VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR);
    // An unset constant is zero, whatever the game used.
    CHECK(!r->state.constants && r->info.pColorBlendState->blendConstants[0]==0);
    r=game({{"blend[0]","disable"},{"blend_factor[2]","0.25"}});
    a=r->info.pColorBlendState->pAttachments;
    CHECK(r->ok && !a[0].blendEnable && a[1].blendEnable && r->info.pColorBlendState->blendConstants[2]==.25f);
    r=game({{"mask","f"}});
    CHECK(r->ok && r->info.pColorBlendState->blendConstants[0]==.5f);
    for (auto [text,mask]:std::initializer_list<std::pair<const char *,u32>>{{"a",10},{"0xf",15},{"15",15},{"10",10},{"0",0}}) {
        r=game({{"mask[0]",text}});
        CHECK(r->ok && r->info.pColorBlendState->pAttachments[0].colorWriteMask==mask);
    }
    for (const char *bad:{"16","ff","x",""}) CHECK(!game({{"mask",bad}})->ok);
    CHECK(rejects(game,"blend","add src1_color zero") && rejects(game,"blend","add one") && rejects(game,"blend[1]","mix one zero"));
    CHECK(rejects(game,"mask[8]","1") && rejects(game,"blend_factor[4]","1") && rejects(game,"blend_factor","1"));

    r=game({{"stencil_enable","yes"},{"stencil_read_mask","0xf0"},{"stencil_write_mask","3c"},{"stencil_ref","17"},
            {"stencil_front","not_equal replace incr_sat decr"},{"stencil_back","d3d11_comparison_always keep zero invert"}});
    const auto &d=*r->info.pDepthStencilState;
    CHECK(r->ok && d.stencilTestEnable && d.front.compareMask==0xf0 && d.back.writeMask==0x3c && d.front.reference==17);
    CHECK(d.front.compareOp==VK_COMPARE_OP_NOT_EQUAL && d.front.passOp==VK_STENCIL_OP_REPLACE &&
          d.front.depthFailOp==VK_STENCIL_OP_INCREMENT_AND_CLAMP && d.front.failOp==VK_STENCIL_OP_DECREMENT_AND_WRAP);
    CHECK(d.back.compareOp==VK_COMPARE_OP_ALWAYS && d.back.passOp==VK_STENCIL_OP_KEEP &&
          d.back.depthFailOp==VK_STENCIL_OP_ZERO && d.back.failOp==VK_STENCIL_OP_INVERT);
    CHECK(rejects(game,"stencil_front","always keep keep") && rejects(game,"stencil_ref","one"));
    r=game({{"depth_enable","off"},{"depth_write_mask","zero"},{"depth_func","always"}});
    CHECK(r->ok && !r->info.pDepthStencilState->depthTestEnable && !r->info.pDepthStencilState->depthWriteEnable);

    r=game({{"depth_bias","-3"},{"slope_scaled_depth_bias","1.5"},{"depth_bias_clamp","0.01"},{"cull","front"},
            {"front","counterclockwise"},{"fill","wireframe"},{"topology","triangle_strip"},{"depth_clip_enable","true"}});
    const auto *rs=r->info.pRasterizationState;
    CHECK(r->ok && rs->depthBiasEnable && rs->depthBiasConstantFactor==-3 && rs->depthBiasSlopeFactor==1.5f && rs->depthBiasClamp==.01f);
    CHECK(rs->cullMode==VK_CULL_MODE_FRONT_BIT && rs->frontFace==VK_FRONT_FACE_COUNTER_CLOCKWISE &&
          rs->polygonMode==VK_POLYGON_MODE_LINE && !rs->depthClampEnable);
    CHECK(r->info.pInputAssemblyState->topology==VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP &&
          r->info.pInputAssemblyState->primitiveRestartEnable);
    r=game({{"topology","line_list"},{"depth_clip_enable","false"},{"sample_mask","0x1"}});
    CHECK(r->ok && r->info.pInputAssemblyState->topology==VK_PRIMITIVE_TOPOLOGY_LINE_LIST &&
          !r->info.pInputAssemblyState->primitiveRestartEnable && r->info.pRasterizationState->depthClampEnable &&
          *r->info.pMultisampleState->pSampleMask==1);
    CHECK(rejects(game,"topology","point_list") && rejects(game,"fill","dotted") && rejects(game,"unknown","1"));
    // An offset of the game's stays where the script names only one part.
    Case biased;
    biased.bias=true;
    r=biased({{"depth_bias","0"}});
    CHECK(r->ok && r->info.pRasterizationState->depthBiasEnable && r->info.pRasterizationState->depthBiasSlopeFactor==3);

    r=game({{"scissor_enable","no"}});
    CHECK(r->ok && !r->state.wholeTarget && r->info.pViewportState->pScissors[0].extent.width==0x7fffffff);
    r=game({{"scissor_enable","true"}});
    CHECK(r->ok && r->info.pViewportState->pScissors[0].extent.width==3);

    // Values that the pipeline leaves dynamic belong to the draw or are
    // out of reach. Features that the game did not enable are too.
    Case live;
    live.dynamic={VK_DYNAMIC_STATE_SCISSOR,VK_DYNAMIC_STATE_BLEND_CONSTANTS,VK_DYNAMIC_STATE_DEPTH_BIAS,
                  VK_DYNAMIC_STATE_STENCIL_REFERENCE,VK_DYNAMIC_STATE_PRIMITIVE_TOPOLOGY};
    live.features={};
    r=live({{"scissor_enable","false"},{"blend","add blend_factor zero"},{"blend_factor[3]","1"}});
    CHECK(r->ok && r->state.wholeTarget && r->state.constants && (*r->state.constants)[3]==1 && (*r->state.constants)[0]==0);
    CHECK(rejects(live,"depth_bias","1") && rejects(live,"stencil_ref","1") && rejects(live,"topology","line_list"));
    CHECK(rejects(live,"fill","wireframe") && rejects(live,"depth_clip_enable","false") && !live({{"blend[1]","add one one"}})->ok);
    CHECK(live({{"blend","add one one"}})->ok);

    Case front;
    front.present=true;
    front.features.depthClamp=VK_FALSE;
    r=front({{"scissor_enable","false"},{"depth_enable","true"},{"stencil_enable","true"},{"depth_clip_enable","false"}});
    CHECK(r->ok && !r->state.wholeTarget && !r->state.depth.depthTestEnable && !r->state.depth.stencilTestEnable);
    return 0;
}
