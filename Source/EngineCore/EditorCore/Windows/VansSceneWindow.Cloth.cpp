#include "VansSceneWindow.h"
#include "../../EngineAPILayer/Public/IEngineEditorAPI.h"
#include "../VansEditorSelectionService.h"
#include "imgui.h"

#include <algorithm>
#include <cmath>
#include <limits>

bool VansGraphics::VansSceneWindow::DrawClothAuthoring(Vans::EditorAPI::IEngineEditorAPI& api,
    const glm::mat4& vp,glm::vec2 origin,glm::vec2 size,bool interactive)
{
    Vans::EditorAPI::IClothEditorAPI& clothAPI=api;
    Vans::EditorAPI::IPlayModeEditorAPI& playAPI=api;
    auto& selection=Vans::VansEditorSelectionService::Get();
    if(!selection.ClothVertices())return false;
    if(playAPI.GetPlayState()!=Vans::EditorAPI::EnginePlayState::Edit ||
        !clothAPI.GetClothStatus(selection.ClothVertices()->entityGuid).configured ||
        selection.EntityGuid()!=selection.ClothVertices()->entityGuid)
    {selection.EndClothVertices();return false;}
    Vans::EditorAPI::ClothAuthoringMesh mesh;std::string error;
    if(!clothAPI.GetClothAuthoringMesh(selection.ClothVertices()->entityGuid,mesh,error) ||
        mesh.fingerprint!=selection.ClothVertices()->geometryFingerprint)
    {selection.EndClothVertices();return false;}
    if(interactive && ImGui::IsKeyPressed(ImGuiKey_Escape,false))
    {selection.EndClothVertices();return false;}

    auto* draw=ImGui::GetWindowDrawList();
    draw->PushClipRect({origin.x,origin.y},{origin.x+size.x,origin.y+size.y},true);
    const auto vector=[](const Vans::EditorAPI::Vec3& p){return glm::vec3(p.x,p.y,p.z);};
    const auto project=[&](const glm::vec3& point,ImVec2& screen,float& depth)
    {
        const auto clip=vp*glm::vec4(point,1);
        if(!std::isfinite(clip.w)||clip.w<=0 || !std::isfinite(clip.x)||!std::isfinite(clip.y)||!std::isfinite(clip.z))return false;
        depth=clip.z/clip.w;
        if(depth<0 || depth>1)return false;
        screen={origin.x+(clip.x/clip.w*.5f+.5f)*size.x,origin.y+(-clip.y/clip.w*.5f+.5f)*size.y};
        return true;
    };
    const auto line=[&](const glm::vec3& a,const glm::vec3& b,ImU32 color,float width)
    {
        ImVec2 p,q;float d;
        if(project(a,p,d)&&project(b,q,d))draw->AddLine(p,q,color,width);
    };
    for(std::size_t t=0;t+2<mesh.triangles.size();t+=3)
        for(unsigned e=0;e<3;++e)
        {
            const auto a=mesh.triangles[t+e],b=mesh.triangles[t+(e+1)%3];
            if(a<mesh.worldPositions.size()&&b<mesh.worldPositions.size())
                line(vector(mesh.worldPositions[a]),vector(mesh.worldPositions[b]),IM_COL32(80,200,240,55),1);
        }
    constexpr unsigned segments=32;
    for(const auto& sphere:mesh.collisionSpheres)
        for(unsigned plane=0;plane<3;++plane)
            for(unsigned segment=0;segment<segments;++segment)
            {
                const auto point=[&](unsigned s)
                {
                    const float angle=6.28318530718f*s/segments;
                    auto p=vector(sphere.center);
                    p[(plane+1)%3]+=sphere.radius*std::cos(angle);p[(plane+2)%3]+=sphere.radius*std::sin(angle);
                    return p;
                };
                line(point(segment),point(segment+1),IM_COL32(255,180,75,190),1.5f);
            }
    for(std::size_t c=0;c+1<mesh.capsuleSpherePairs.size();c+=2)
    {
        const auto a=mesh.capsuleSpherePairs[c],b=mesh.capsuleSpherePairs[c+1];
        if(a>=mesh.collisionSpheres.size()||b>=mesh.collisionSpheres.size())continue;
        const auto& sa=mesh.collisionSpheres[a];const auto& sb=mesh.collisionSpheres[b];
        auto axis=vector(sb.center)-vector(sa.center);const auto length=glm::length(axis);
        if(length<=std::abs(sb.radius-sa.radius)||length<=1.0e-6f)continue;
        axis/=length;
        const float slope=(sb.radius-sa.radius)/length;
        const auto u=glm::normalize(glm::cross(axis,std::abs(axis.y)<.9f?glm::vec3(0,1,0):glm::vec3(1,0,0)));
        const auto v=glm::cross(axis,u);
        for(unsigned s=0;s<8;++s)
        {
            const float angle=6.28318530718f*s/8;
            const auto normal=(u*std::cos(angle)+v*std::sin(angle))*std::sqrt(1-slope*slope)-axis*slope;
            line(vector(sa.center)+normal*sa.radius,vector(sb.center)+normal*sb.radius,IM_COL32(255,180,75,190),1.5f);
        }
    }
    const auto mouse=ImGui::GetMousePos();
    float bestSquare=81,bestDepth=std::numeric_limits<float>::max();
    std::optional<std::uint32_t> hovered;
    for(std::uint32_t vertex=0;vertex<mesh.worldPositions.size();++vertex)
    {
        ImVec2 screen;float depth;
        if(!project(vector(mesh.worldPositions[vertex]),screen,depth))continue;
        const auto chosen=selection.ClothVertices()->vertex==vertex;
        draw->AddCircleFilled(screen,chosen?5.f:2.f,chosen?IM_COL32(255,245,110,255):IM_COL32(100,220,255,180));
        if(chosen)draw->AddText({screen.x+7,screen.y-7},IM_COL32(255,245,110,255),std::to_string(vertex).c_str());
        const float square=(screen.x-mouse.x)*(screen.x-mouse.x)+(screen.y-mouse.y)*(screen.y-mouse.y);
        if(square<bestSquare || (std::abs(square-bestSquare)<.25f && depth<bestDepth))
        {bestSquare=square;bestDepth=depth;hovered=vertex;}
    }
    draw->AddText({origin.x+10,origin.y+10},IM_COL32(100,220,255,255),"Cloth vertices (X-ray): click a point; Esc finishes");
    if(!mesh.diagnostic.empty())draw->AddText({origin.x+10,origin.y+29},IM_COL32(255,150,85,255),mesh.diagnostic.c_str());
    draw->PopClipRect();
    if(interactive && hovered && !ImGui::GetIO().KeyAlt && !ImGui::GetIO().AppFocusLost &&
        !ImGui::IsMouseDown(ImGuiMouseButton_Right) && !ImGui::GetDragDropPayload() && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        selection.SelectClothVertex(*hovered);
    return true;
}
