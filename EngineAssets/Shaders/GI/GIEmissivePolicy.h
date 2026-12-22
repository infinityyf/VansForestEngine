#ifndef GI_EMISSIVE_POLICY_INCLUDED
#define GI_EMISSIVE_POLICY_INCLUDED
// Square octahedral grid including both boundaries. One position/luminance word precedes the area table.
#define GI_EMITTER_SIDE 9u
#define GI_EMITTER_WORDS (1u + (GI_EMITTER_SIDE * GI_EMITTER_SIDE + 3u) / 4u)
#define GI_EMITTER_LIMIT 32u
#endif
