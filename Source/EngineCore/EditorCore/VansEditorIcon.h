#pragma once

namespace VansGraphics
{
// 仅表示 Editor 视觉语义；视图模型可以使用，不依赖 ImGui 或渲染资源。
enum class VansEditorIcon
{
    Folder, Save, SaveAll, Undo, Redo, Move, Rotate, Scale, Cube, Sphere,
    Texture, Scene, Light, Terrain, Plant, Spline, Grid, Magnet, Camera,
    Play, Pause, Stop, Node, Timeline, Screen, Script, Console, Profiler,
    Settings, Search, Refresh, Document, Audio, Bone, Socket, Particle, Lock, Unlock,
    Raise, Lower, Smooth, Flatten, Noise, Paint, Erase,
    BrushSmoothCircle, BrushLinearCircle, BrushSphere, BrushTip, BrushSoftSquare,
    BrushRidge, BrushCrater, BrushRocky, FrameSelection
};
}
