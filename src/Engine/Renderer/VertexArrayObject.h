// Copyright (c) 2016, PG, All rights reserved.
#ifndef VERTEXARRAYOBJECT_H
#define VERTEXARRAYOBJECT_H

#include "Resource.h"
#include "Graphics_fwd.h"
#include "Color.h"
#include "Vectors.h"
#include "noinclude.h"
#include "types.h"

#include <array>
#include <span>
#include <utility>
#include <vector>

class VertexArrayObject : public Resource {
    MOVECONSTRUCTONLY(VertexArrayObject)
   public:
    constexpr VertexArrayObject(DrawPrimitive primitive = DrawPrimitive{2} /* TRIANGLES */,
                                DrawUsageType usage = DrawUsageType{0} /* STATIC */, bool keepInSystemMemory = false)
        : Resource(VAO), primitive(primitive), usage(usage), bKeepInSystemMemory(keepInSystemMemory) {}
    ~VertexArrayObject() override = default;

    class Temp;

    // an empty scratch vao for immediate draws on the main thread, borrowed until the returned handle goes out of scope.
    // handles nest, so code holding one can call anything else that draws.
    [[nodiscard]] static Temp temp(DrawPrimitive primitive) noexcept;

    void clear() noexcept;

    void addVertex(vec3 v) noexcept;
    inline void addVertex(vec2 v) noexcept { return addVertex(vec3{v.x, v.y, 0.f}); }
    inline void addVertex(float x, float y, float z = 0.f) noexcept { return addVertex(vec3{x, y, z}); }
    void addVertices(std::vector<vec3> vertices) noexcept;
    void addVertices(std::span<const vec3> vertices) noexcept;

    void addTexcoord(vec2 uv) noexcept;
    inline void addTexcoord(float u, float v) noexcept { return addTexcoord(vec2{u, v}); }

    void addTexcoords(std::vector<vec2> texcoords) noexcept;
    void addTexcoords(std::span<const vec2> texcoords) noexcept;

    void addNormal(vec3 normal) noexcept;
    inline void addNormal(float x, float y, float z) noexcept { return addNormal(vec3{x, y, z}); }
    void addNormals(std::vector<vec3> normals) noexcept;
    void addNormals(std::span<const vec3> normals) noexcept;

    void addColor(Color color) noexcept;
    void addColors(std::vector<Color> color) noexcept;
    void addColors(std::span<const Color> color) noexcept;

    void setVertex(int index, vec2 v) noexcept;
    void setVertex(int index, vec3 v) noexcept;
    inline void setVertex(int index, float x, float y, float z = 0.f) noexcept {
        return setVertex(index, vec3{x, y, z});
    }

    void setVertices(std::span<const vec3> vertices) noexcept;
    void setTexcoords(std::span<const vec2> texcoords) noexcept;
    void setNormals(std::span<const vec3> normals) noexcept;
    void setColors(std::span<const Color> colors) noexcept;

    void setVertices(std::vector<vec3> &&vertices) noexcept;
    void setTexcoords(std::vector<vec2> &&texcoords) noexcept;
    void setNormals(std::vector<vec3> &&normals) noexcept;
    void setColors(std::vector<Color> &&colors) noexcept;

    void setVertices(const std::vector<vec3> &vertices) noexcept;
    void setTexcoords(const std::vector<vec2> &texcoords) noexcept;
    void setNormals(const std::vector<vec3> &normals) noexcept;
    void setColors(const std::vector<Color> &colors) noexcept;

    void setColor(int index, Color color) noexcept;

    inline void setType(DrawPrimitive primitive) noexcept { this->primitive = primitive; }
    // draws every blockSize vertices through the same pattern of indices into them (TRIANGLES only), so that a mesh of
    // equal blocks stores the vertices its triangles share once. the draw range then counts these indices
    void setBlockIndices(std::span<const u16> pattern, u16 blockSize) noexcept;
    // the indices setBlockIndices() draws for blocks [0, numBlocks), which backends keep in one buffer per pattern
    static void writeBlockIndices(std::span<const u16> pattern, u16 blockSize, u32 numBlocks, u32 *out) noexcept;

    // rewrites QUADS and TRIANGLE_FAN vertex data into a TRIANGLES list, for backends that can't draw them natively.
    // returns the primitive to draw the outputs with; other primitives come back unchanged and leave the outputs empty
    static DrawPrimitive convertToTriangles(DrawPrimitive primitive, std::span<const vec3> vertices,
                                            std::span<const vec2> texcoords, std::span<const Color> colors,
                                            std::vector<vec3> &outVertices, std::vector<vec2> &outTexcoords,
                                            std::vector<Color> &outColors);

    // the two triangles every backend draws a quad as, by corner (convertToTriangles() writes them out like this)
    static constexpr std::array<u16, 6> QUAD_TRIANGLES{0, 1, 2, 0, 2, 3};

    void setDrawRange(int fromIndex, int toIndex) noexcept;

    // optimization: pre-allocate space to avoid reallocations during batch operations
    void reserve(size_t vertexCount) noexcept;

    [[nodiscard]] inline DrawPrimitive getPrimitive() const noexcept { return this->primitive; }
    [[nodiscard]] inline DrawUsageType getUsage() const noexcept { return this->usage; }

    [[nodiscard]] std::span<const vec3> getVertices() const noexcept;
    [[nodiscard]] std::span<const vec2> getTexcoords() const noexcept;
    [[nodiscard]] std::span<const vec3> getNormals() const noexcept;
    [[nodiscard]] std::span<const Color> getColors() const noexcept;

    [[nodiscard]] inline unsigned int getNumVertices() const noexcept { return this->iNumVertices; }
    [[nodiscard]] inline bool hasTexcoords() const noexcept {
        return this->bHasTexcoords || this->texcoords.size() > 0;
    }
    [[nodiscard]] inline bool hasColors() const noexcept { return this->bHasColors || this->colors.size() > 0; }

    virtual void draw() { assert(false); }  // implementation dependent (gl/dx11/etc.)

    VertexArrayObject *asVAO() final { return this; }
    [[nodiscard]] const VertexArrayObject *asVAO() const final { return this; }

   protected:
    // the [start, end) range to draw, from setDrawRange(), of the vertices or the block indices
    [[nodiscard]] std::pair<int, int> getDrawRange() const noexcept;

    // the part of the convertToTriangles() output that draws the whole quads or fan triangles in the vertex range
    // [start, end). other primitives keep the range
    [[nodiscard]] static std::pair<int, int> convertedRange(DrawPrimitive primitive,
                                                            std::pair<int, int> range) noexcept;

    // the source vertex that a vertex of the convertToTriangles() output copies
    [[nodiscard]] static u32 convertedSource(DrawPrimitive primitive, u32 index) noexcept;

    // moves the pending setVertex()/setColor() changes into dirty, as the sorted indices of the vertices of the baked
    // convertToTriangles() output (numConverted of them) that copy a changed vertex
    void takeConvertedUpdates(u32 numConverted, std::vector<u32> &dirty);

    void init() override;
    void initAsync() override;
    void destroy() override;

    std::vector<vec3> vertices;
    std::vector<vec2> texcoords;
    std::vector<vec3> normals;
    std::vector<Color> colors;

    std::vector<int> partialUpdateVertexIndices;
    std::vector<int> partialUpdateColorIndices;

    // see setBlockIndices(), empty to draw the vertices in order
    std::vector<u16> blockIndices;
    u16 blockSize{0};

    unsigned int iNumVertices{0};
    int iDrawRangeFromIndex{-1};
    int iDrawRangeToIndex{-1};

    DrawPrimitive primitive;
    DrawUsageType usage;
    bool bKeepInSystemMemory;
    bool bHasTexcoords{false};
    bool bHasColors{false};
};

class VertexArrayObject::Temp {
    NOCOPY_NOMOVE(Temp)
   public:
    ~Temp();

    [[nodiscard]] VertexArrayObject *get() const noexcept { return this->vao; }
    VertexArrayObject *operator->() const noexcept { return this->vao; }
    VertexArrayObject &operator*() const noexcept { return *this->vao; }

   private:
    friend class VertexArrayObject;
    explicit Temp(VertexArrayObject *vao) noexcept : vao(vao) {}

    VertexArrayObject *vao;
};

#endif
