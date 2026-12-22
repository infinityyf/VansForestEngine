# meshoptimizer

Upstream: https://github.com/zeux/meshoptimizer

Pinned release: v1.0, commit 73583c335e541c139821d0de2bf5f12960a04941.
License: MIT (LICENSE.md). Upstream src and CMakeLists.txt are unmodified.

Built as a private static dependency of ForestEditorCore only. Its include path
is not exported through ForestThirdParty or ForestRuntimeCore. Only the generic
EditorCore/ModelLod builder includes meshoptimizer.h. Runtime assets contain
ordinary model/material/texture GUIDs and never invoke this library.
