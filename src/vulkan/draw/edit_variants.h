#pragma once
#include "state.h"
#include "shader/draw_edits.h"

namespace ef {struct DrawEdits;struct Input;struct Packet;struct ShaderRule;}
namespace ef::vk {
// Where the values of DrawEdits start in the extra uniform block: behind
// the emission's four, or behind the parameters of a ShaderRegex variant.
constexpr u32 edit_offset(FragmentMode mode) {return mode==FragmentMode::Script?4112:16;}
// What of a draw's edits this pass can show on top of the given variant.
// None when there is nothing to show, such as coordinates that no program
// of the pass reads.
std::optional<EditKey> edit_key(GraphicsPipeline &layout,const Input &input,const DrawEdits &edits,
                                FragmentMode mode,bool wide,bool rain,bool noFade);
std::shared_ptr<CustomPipeline> edit_pipeline(GraphicsPipeline &layout,const EditKey &key);
// Builds it on the worker, ahead of a draw that will need it.
void warm_edit(GraphicsPipeline &layout,const EditKey &key);

// Everything a build reads, owned, so that the worker can run it while the
// game goes on. The draw path uses the same.
struct EditSource {
    std::shared_ptr<const PipelineRecipe> recipe;
    std::shared_ptr<const PipelineLayout> layout;
    // With UV0 for a mask, in passes that only write depth.
    std::shared_ptr<const GraphicsShader> vertex,pixel;
    std::optional<u32> fade; // the draw thread may still learn it
    EditKey key;
    FragmentEdits edit;
    u32 position{}; // vertex input that holds the mesh at rest
    u32 stride{};
};
struct EditProgram {std::vector<u32> vertex,pixel;}; // vertex only where it changes
std::optional<EditSource> edit_source(const GraphicsPipeline &layout,const EditKey &key);
EditProgram edit_program(const EditSource &source,std::string &error,const Interface *ps=nullptr,
                         const std::vector<ShaderRule> *rules=nullptr);
} // namespace ef::vk
