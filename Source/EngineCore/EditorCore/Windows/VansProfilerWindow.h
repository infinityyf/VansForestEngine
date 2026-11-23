#pragma once
#include "VansBaseWindowComponent.h"
#include "../../Util/VansProfiler.h"
#include "imgui.h"
#include <memory>
#include <vector>

namespace VansGraphics
{
    class VansProfilerWindow : public VansBaseWindowComponent
    {
    public:
        VansProfilerWindow();
        void ShowWindow(Vans::EditorAPI::IEngineEditorAPI&) override;
    private:
        struct HierarchyRow
        {
            uint32_t trackId = 0;
            uint64_t clockId = 0;
            int parent = -1;
            uint16_t depth = 0;
            Vans::ProfileCategory category = Vans::ProfileCategory::Other;
            char name[96] = {};
            double inclusiveUs = 0, selfUs = 0, maxUs = 0;
            uint32_t calls = 0;
            std::vector<size_t> children;
        };
        std::unique_ptr<Vans::ProfileFrame> m_Logical;
        std::unique_ptr<Vans::ProfileFrame> m_Window;
        uint64_t m_LogicalRevision = UINT64_MAX, m_WindowRevision = UINT64_MAX;
        double m_WindowBeginUs = 0, m_WindowEndUs = 0;
        uint64_t m_SelectedFrame = UINT64_MAX, m_SelectedEventId = 0;
        uint32_t m_SelectedTrack = 0, m_FilterMask = 0xffffffffu;
        int m_ContextFrames = 3;
        double m_ViewStartUs = 0, m_ViewEndUs = 16667, m_OriginUs = 0;
        bool m_FollowLatest = true, m_ShowCpu = true, m_ShowGpu = true, m_ShowFlows = true;
        bool m_ResetView = true;
        char m_SearchText[96] = {};
        std::vector<uint32_t> m_FilteredEventIndices;
        std::vector<HierarchyRow> m_HierarchyRows;
        std::vector<std::pair<uint64_t, ImVec2>> m_FlowSources;
        std::vector<std::pair<uint64_t, ImVec2>> m_FlowTargets;
        std::string m_VerifyOutputDirectory;
        int m_VerifyStage = 0, m_VerifyStageFrames = 0;
        double m_VerifyDrawUs[3] = {}, m_VerifyMaximumUs[3] = {};
        unsigned m_VerifySamples[3] = {};
        void AdvanceVerification();
        void DrawProfilerContents();
        void DrawToolbar(bool compact, bool shortPane);
        void DrawFrameHistory(bool shortPane);
        void DrawTimelineView(bool shortPane);
        void PrepareWindow();
        void RefreshWindowSnapshot();
        void DrawTimeRangeControls();
        void DrawTimeline(bool shortPane);
        void DrawTrackLane(const Vans::ProfileFrame& frame, const Vans::ProfileTrack& track,
            double beginUs, double endUs, const ImVec2& origin, float width, float& cursorY);
        void DrawHierarchy(bool compact = false);
        void DrawRawEvents();
        void DrawInspector(bool compact);
        bool IsVisible(const Vans::ProfileEvent& event) const;
        bool IsCategoryVisible(Vans::ProfileCategory category) const;
        bool PassSearch(const Vans::ProfileEvent& event) const;
        uint32_t GetCategoryColor(Vans::ProfileCategory category, uint16_t flags) const;
    };
}
