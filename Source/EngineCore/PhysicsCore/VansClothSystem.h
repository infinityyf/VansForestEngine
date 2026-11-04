#pragma once

// ─── NvCloth core (CPU factory, no CUDA/DX) ────────────────────────────────
#include <NvCloth/Factory.h>
#include <NvCloth/Callbacks.h>

namespace VansEngine
{
    // Process-wide NvCloth CPU factory; each Scene owns its Solver.
    class VansClothSystem
    {
    public:
        static VansClothSystem& GetInstance();

        // Call after VansPhysicsSystem::Initialize().
        // Sets up NvCloth logging, creates the shared CPU factory.
        bool Initialize();

        // Destroy the factory after all Scene worlds. Safe to call multiple times.
        void Shutdown();

        nv::cloth::Factory* GetFactory() const { return m_Factory; }

        bool IsInitialized() const { return m_Factory != nullptr; }

    private:
        VansClothSystem()  = default;
        ~VansClothSystem() = default;
        VansClothSystem(const VansClothSystem&)            = delete;
        VansClothSystem& operator=(const VansClothSystem&) = delete;

        nv::cloth::Factory* m_Factory = nullptr;
    };
}
