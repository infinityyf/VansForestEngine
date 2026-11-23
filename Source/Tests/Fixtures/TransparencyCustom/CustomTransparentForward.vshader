{
  "schemaVersion": 1,
  "name": "CustomTransparentForward",
  "kind": "graphics",
  "passes": [
    "transparent"
  ],
  "vertex": "../../../../EngineAssets/Shaders/Common/DeformedSurface.vert",
  "fragment": "../../../../EngineAssets/Shaders/CustomTransparent/CustomTransparent.frag",
  "depthTest": true,
  "depthWrite": false,
  "depthCompare": "lessOrEqual",
  "cull": "none",
  "colorAttachmentCount": 1,
  "premultipliedAlphaBlend": true,
  "parameters": {
    "tint": {
      "slot": 0,
      "type": "color",
      "value": [
        0.3,
        0.7,
        0.9
      ]
    },
    "opacity": {
      "slot": 1,
      "type": "float",
      "value": 0.45,
      "min": 0,
      "max": 1
    }
  }
}
