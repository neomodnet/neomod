//================ Copyright (c) 2022, PG, All rights reserved. =================//
//
// Purpose:		DirectX baking support for vao
//
// $NoKeywords: $dxvao
//===============================================================================//

#pragma once
#ifndef DIRECTX11VERTEXARRAYOBJECT_H
#define DIRECTX11VERTEXARRAYOBJECT_H

#include "config.h"

#ifdef MCENGINE_FEATURE_DIRECTX11

#include "VertexArrayObject.h"
#include "DirectX11Interface.h"

#include <vector>

class DirectX11VertexArrayObject final : public VertexArrayObject {
    NOCOPY_NOMOVE(DirectX11VertexArrayObject)
   public:
    DirectX11VertexArrayObject(DrawPrimitive primitive = DrawPrimitive{2} /* TRIANGLES */,
                               DrawUsageType usage = DrawUsageType{0} /* STATIC */, bool keepInSystemMemory = false);
    ~DirectX11VertexArrayObject() override { destroy(); }

    void draw() override;

   protected:
    void init() override;
    void initAsync() override;
    void destroy() override;

   private:
    static int primitiveToDirectX(DrawPrimitive primitive);
    static int usageToDirectX(DrawUsageType usage);

    std::vector<DirectX11Interface::SimpleVertex> convertedVertices;

    ID3D11Buffer *vertexBuffer{};
    u32 blockIndexSlot{DirectX11Interface::NO_BLOCK_INDICES};  // from reserveBlockIndices(), with block indices

    DrawPrimitive convertedPrimitive;
};

#endif

#endif
