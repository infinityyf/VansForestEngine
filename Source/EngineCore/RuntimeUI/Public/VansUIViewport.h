#pragma once
#include <cmath>
#include <cstdint>

namespace VansRuntime
{
    // 视口服务独立于图形设备和文档。零文档的游戏也能查询输出尺寸。
    class VansUIViewport
    {
    public:
        void SetOutputSize(std::uint32_t width, std::uint32_t height)
        {
            m_Width = width;
            m_Height = height;
            if (!m_Custom)
            {
                m_W = width;
                m_H = height;
            }
        }
        void SetSceneViewport(double x, double y, double w, double h)
        {
            m_Custom = true;
            m_X = x;
            m_Y = y;
            m_W = w;
            m_H = h;
        }
        std::uint32_t Width() const { return m_Width; }
        std::uint32_t Height() const { return m_Height; }
        bool GetViewSize(double& w,double& h) const
        {
            w=m_Width; h=m_Height;
            return m_Width && m_Height;
        }
        bool TransformMouseToView(double rawX,double rawY,double& x,double& y) const
        {
            if (!Valid()) return false;
            x=(rawX-m_X)*m_Width/m_W;
            y=(rawY-m_Y)*m_Height/m_H;
            return std::isfinite(x) && std::isfinite(y);
        }
        bool TransformViewToMouse(double x,double y,double& rawX,double& rawY) const
        {
            if (!Valid()) return false;
            rawX=x*m_W/m_Width+m_X;
            rawY=y*m_H/m_Height+m_Y;
            return std::isfinite(rawX) && std::isfinite(rawY);
        }
    private:
        bool Valid() const
        {
            return m_Width && m_Height && m_W>0 && m_H>0 && std::isfinite(m_W) && std::isfinite(m_H);
        }
        std::uint32_t m_Width=0, m_Height=0;
        double m_X=0,m_Y=0,m_W=0,m_H=0;
        bool m_Custom=false;
    };
}
