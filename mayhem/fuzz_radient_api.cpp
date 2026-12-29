// libFuzzer harness for Radient's public mutation APIs, driven directly with fuzz-chosen arguments (no importer).
// One source, two targets selected by FUZZ_KIND_*:
//   MESH       IRadientAssetManager::CreateMesh: the bytes are carved into a RadientMeshCreateInfo (vertex layout,
//              vertex buffers, index buffer, primitive range), then the thread pool is drained until the mesh
//              asset leaves PENDING.
//   SCENEOPS   IRadientSceneWriter: the bytes are decoded into a list of writer operations (create / destroy
//              entity, set name, flags, visibility, parent, transform, camera, light, mesh, mesh renderer,
//              remove component, commit) applied to a fresh scene.
// The engine is CPU-only, the thread pool has no workers (the harness runs queued tasks itself) and every input
// builds a fresh engine, so an input's result depends only on that input.
#include <cstdint>
#include <cstring>
#include <vector>

#include "RadientEngine.h"
#include "RadientDataBlob.h"
#include "RadientTestAssetHelpers.hpp"
#include "ThreadPool.hpp"

using namespace Diligent;
using namespace Diligent::Testing;

namespace
{

// Reads the input front to back; once it is exhausted every read yields zero.
class Reader
{
public:
    Reader(const uint8_t* pData, size_t Size) :
        m_pData{pData}, m_Size{Size} {}

    uint8_t U8() { return m_Pos < m_Size ? m_pData[m_Pos++] : 0; }
    uint16_t U16()
    {
        const uint16_t Lo = U8();
        return static_cast<uint16_t>(Lo | (static_cast<uint16_t>(U8()) << 8));
    }
    uint32_t U32()
    {
        const uint32_t Lo = U16();
        return Lo | (static_cast<uint32_t>(U16()) << 16);
    }
    uint64_t U64()
    {
        const uint64_t Lo = U32();
        return Lo | (static_cast<uint64_t>(U32()) << 32);
    }
    float F32()
    {
        const uint32_t Bits = U32();
        float          Val;
        std::memcpy(&Val, &Bits, sizeof(Val));
        return Val;
    }
    // Up to Len bytes from the current position (fewer when the input ends).
    const uint8_t* Take(size_t Len, size_t& Got)
    {
        Got = Len < m_Size - m_Pos ? Len : m_Size - m_Pos;
        const uint8_t* p = m_pData + m_Pos;
        m_Pos += Got;
        return p;
    }
    size_t Remaining() const { return m_Size - m_Pos; }

private:
    const uint8_t* m_pData;
    size_t         m_Size;
    size_t         m_Pos = 0;
};

void Drain(IThreadPool& Pool, IRadientAsset* pAsset)
{
    // Run queued tasks on this thread until the asset leaves PENDING or there is nothing left to run.
    while (GetRadientAssetLoadStatus(pAsset) == RADIENT_STATUS_PENDING)
    {
        if (!Pool.ProcessTask(0, false))
            break;
    }
}

const char* const kSemantics[] = {"POSITION", "NORMAL", "TANGENT", "TEXCOORD_0", "TEXCOORD_1", "COLOR_0", "JOINTS_0", "WEIGHTS_0"};

RefCntAutoPtr<IRadientDataBlob> MakeBlob(const uint8_t* pData, size_t Size)
{
    RadientDataBlobCreateInfo CI;
    CI.Size  = Size;
    CI.pData = pData;
    RefCntAutoPtr<IRadientDataBlob> pBlob;
    CreateRadientDataBlob(CI, RADIENT_DATA_BLOB_STORAGE_MODE_COPY, pBlob.GetAddressOfEmpty());
    return pBlob;
}

#if defined(FUZZ_KIND_MESH)

int FuzzMesh(IRadientAssetManager& Manager, IThreadPool& Pool, Reader& In)
{
    constexpr size_t kMaxAttribs = 6;
    constexpr size_t kMaxBuffers = 2;

    // Header: layout.
    const uint32_t VertexCount = In.U16();
    const uint32_t NumAttribs  = In.U8() % (kMaxAttribs + 1);
    const uint32_t NumBuffers  = In.U8() % (kMaxBuffers + 1);

    RadientVertexAttributeDesc    Attribs[kMaxAttribs];
    RadientVertexBufferLayoutDesc Buffers[kMaxBuffers];
    for (size_t i = 0; i < kMaxAttribs; ++i)
    {
        const uint8_t Sem   = In.U8();
        const uint8_t Buf   = In.U8();
        const uint8_t Off   = In.U8();
        const uint8_t Type  = In.U8();
        const uint8_t Cnt   = In.U8();
        const uint8_t Flags = In.U8();

        RadientVertexAttributeDesc& A = Attribs[i];
        A.Semantic                    = kSemantics[Sem % (sizeof(kSemantics) / sizeof(kSemantics[0]))];
        A.BufferIndex                 = Buf % (kMaxBuffers + 1); // may exceed BufferCount: the API must reject it
        A.ByteOffset                  = (Flags & 1) ? RADIENT_VERTEX_AUTO_OFFSET : Off;
        A.ComponentType               = static_cast<RADIENT_VERTEX_COMPONENT_TYPE>(Type % 10);
        A.ComponentCount              = Cnt % 6;
        A.Normalized                  = (Flags & 2) != 0;
    }
    for (size_t i = 0; i < kMaxBuffers; ++i)
    {
        const uint8_t Stride = In.U8();
        const uint8_t Auto   = In.U8();
        Buffers[i].ByteStride = (Auto & 1) ? RADIENT_VERTEX_AUTO_STRIDE : Stride;
    }

    // Header: indices and the primitive range.
    const uint8_t  IndexTypeByte = In.U8();
    const uint32_t IndexCount    = In.U16();
    RadientMeshPrimitiveCreateInfo Primitive;
    Primitive.FirstElement = In.U16();
    Primitive.ElementCount = In.U16();
    RadientBounds Bounds;
    const bool    HasBounds = (In.U8() & 1) != 0;
    if (HasBounds)
    {
        Bounds.Min = {In.F32(), In.F32(), In.F32()};
        Bounds.Max = {In.F32(), In.F32(), In.F32()};
        Primitive.pLocalBounds = &Bounds;
    }

    // Payload: vertex buffer 0, vertex buffer 1, then the index buffer gets the rest.
    size_t         Len0 = 0, Len1 = 0, LenI = 0;
    const size_t   Want0 = In.U16();
    const size_t   Want1 = In.U16();
    const uint8_t* pV0   = In.Take(Want0, Len0);
    const uint8_t* pV1   = In.Take(Want1, Len1);
    const uint8_t* pIdx  = In.Take(In.Remaining(), LenI);

    auto pBlob0 = MakeBlob(pV0, Len0);
    auto pBlob1 = MakeBlob(pV1, Len1);
    auto pIBlob = MakeBlob(pIdx, LenI);
    if (!pBlob0 || !pBlob1 || !pIBlob)
        return 0;

    IRadientDataBlob* VertexBuffers[kMaxBuffers] = {pBlob0, pBlob1};

    RadientMeshCreateInfo MeshCI;
    MeshCI.VertexData.VertexLayout.pAttributes     = Attribs;
    MeshCI.VertexData.VertexLayout.AttributeCount  = NumAttribs;
    MeshCI.VertexData.VertexLayout.pBuffers        = Buffers;
    MeshCI.VertexData.VertexLayout.BufferCount     = NumBuffers;
    MeshCI.VertexData.ppVertexBuffers              = VertexBuffers;
    MeshCI.VertexData.VertexCount                  = VertexCount;
    if (IndexTypeByte % 4 != 0)
    {
        MeshCI.IndexData.pIndexBuffer = pIBlob;
        MeshCI.IndexData.IndexCount   = IndexCount;
        MeshCI.IndexData.IndexType    = static_cast<RADIENT_INDEX_TYPE>(IndexTypeByte % 4);
    }
    MeshCI.pPrimitives    = &Primitive;
    MeshCI.PrimitiveCount = 1;

    RefCntAutoPtr<IRadientMeshAsset> pMesh;
    const RADIENT_STATUS             Status = Manager.CreateMesh(MeshCI, pMesh.GetAddressOfEmpty());
    if ((Status == RADIENT_STATUS_PENDING || Status == RADIENT_STATUS_OK) && pMesh)
        Drain(Pool, pMesh);
    return 0;
}

#elif defined(FUZZ_KIND_SCENEOPS)

int FuzzSceneOps(IRadientEngine& Engine, IRadientAssetManager& Manager, IThreadPool& Pool, Reader& In)
{
    RefCntAutoPtr<IRadientScene> pScene;
    if (Engine.CreateScene({}, pScene.GetAddressOfEmpty()) != RADIENT_STATUS_OK)
        return -1;
    RefCntAutoPtr<IRadientSceneWriter> pWriter;
    if (Engine.CreateSceneWriter(pScene, pWriter.GetAddressOfEmpty()) != RADIENT_STATUS_OK)
        return -1;

    // One fixed valid triangle mesh that SetMesh can attach.
    RefCntAutoPtr<IRadientMeshAsset> pMesh;
    {
        static const float Positions[9] = {0, 0, 0, 1, 0, 0, 0, 1, 0};
        auto               pBlob        = MakeBlob(reinterpret_cast<const uint8_t*>(Positions), sizeof(Positions));
        RadientVertexAttributeDesc    Attrib;
        Attrib.Semantic       = "POSITION";
        Attrib.ByteOffset     = 0;
        Attrib.ComponentType  = RADIENT_VERTEX_COMPONENT_TYPE_FLOAT32;
        Attrib.ComponentCount = 3;
        RadientVertexBufferLayoutDesc BufLayout;
        BufLayout.ByteStride = 12;
        IRadientDataBlob* Buffers[1] = {pBlob};
        RadientMeshPrimitiveCreateInfo Primitive;
        Primitive.ElementCount = 3;
        RadientMeshCreateInfo MeshCI;
        MeshCI.VertexData.VertexLayout.pAttributes    = &Attrib;
        MeshCI.VertexData.VertexLayout.AttributeCount = 1;
        MeshCI.VertexData.VertexLayout.pBuffers       = &BufLayout;
        MeshCI.VertexData.VertexLayout.BufferCount    = 1;
        MeshCI.VertexData.ppVertexBuffers             = Buffers;
        MeshCI.VertexData.VertexCount                 = 3;
        MeshCI.pPrimitives                            = &Primitive;
        MeshCI.PrimitiveCount                         = 1;
        if (pBlob && Manager.CreateMesh(MeshCI, pMesh.GetAddressOfEmpty()) == RADIENT_STATUS_PENDING && pMesh)
            Drain(Pool, pMesh);
    }

    static const char* const Names[] = {nullptr, "", "a", "node", "a name with spaces"};

    std::vector<RadientEntityID> Entities;
    // An entity operand: usually one created earlier (possibly destroyed since), sometimes an arbitrary id.
    auto Pick = [&](Reader& R) -> RadientEntityID {
        const uint8_t Sel = R.U8();
        if (Sel < 224 && !Entities.empty())
            return Entities[Sel % Entities.size()];
        return Sel < 240 ? InvalidRadientEntityID : R.U64();
    };

    for (int Op = 0; Op < 256 && In.Remaining() > 0; ++Op)
    {
        switch (In.U8() % 14)
        {
            case 0:
            {
                RadientEntityDesc Desc;
                Desc.Name   = Names[In.U8() % 5];
                Desc.Parent = Pick(In);
                Desc.Flags  = static_cast<RADIENT_ENTITY_FLAGS>(In.U32());
                Desc.Transform.Position = {In.F32(), In.F32(), In.F32()};
                Desc.Transform.Rotation = {In.F32(), In.F32(), In.F32(), In.F32()};
                Desc.Transform.Scale    = {In.F32(), In.F32(), In.F32()};
                RadientEntityID Id      = InvalidRadientEntityID;
                if (pWriter->CreateEntity(Desc, Id) == RADIENT_STATUS_OK)
                    Entities.push_back(Id);
                break;
            }
            case 1: pWriter->DestroyEntity(Pick(In)); break;
            case 2:
            {
                const RadientEntityID E = Pick(In);
                pWriter->SetEntityName(E, Names[In.U8() % 5]);
                break;
            }
            case 3:
            {
                const RadientEntityID E = Pick(In);
                pWriter->SetEntityFlags(E, static_cast<RADIENT_ENTITY_FLAGS>(In.U32()));
                break;
            }
            case 4:
            {
                const RadientEntityID E = Pick(In);
                pWriter->SetEntityOwnVisibility(E, In.U8() & 1);
                break;
            }
            case 5:
            {
                const RadientEntityID E = Pick(In);
                const RadientEntityID P = Pick(In);
                pWriter->SetParent(E, P, In.U8() & 1);
                break;
            }
            case 6:
            {
                const RadientEntityID E = Pick(In);
                RadientTransform      T;
                T.Position = {In.F32(), In.F32(), In.F32()};
                T.Rotation = {In.F32(), In.F32(), In.F32(), In.F32()};
                T.Scale    = {In.F32(), In.F32(), In.F32()};
                pWriter->SetLocalTransform(E, T);
                break;
            }
            case 7:
            {
                const RadientEntityID E = Pick(In);
                RadientCameraComponent C;
                C.Projection               = static_cast<RADIENT_CAMERA_PROJECTION>(In.U8() % 3);
                C.HorizontalAperture       = In.F32();
                C.VerticalAperture         = In.F32();
                C.HorizontalApertureOffset = In.F32();
                C.VerticalApertureOffset   = In.F32();
                C.FocalLength              = In.F32();
                C.ClippingRange            = {In.F32(), In.F32()};
                C.FStop                    = In.F32();
                C.FocusDistance            = In.F32();
                pWriter->SetCamera(E, C);
                break;
            }
            case 8:
            {
                const RadientEntityID E = Pick(In);
                RadientLightComponent L;
                L.Type                   = static_cast<RADIENT_LIGHT_TYPE>(In.U8() % (RADIENT_LIGHT_TYPE_COUNT + 1));
                L.Color                  = {In.F32(), In.F32(), In.F32()};
                L.Intensity              = In.F32();
                L.Range                  = In.F32();
                L.Exposure               = In.F32();
                L.ColorTemperature       = In.F32();
                L.Radius                 = In.F32();
                L.Angle                  = In.F32();
                L.InnerConeAngle         = In.F32();
                L.OuterConeAngle         = In.F32();
                L.ShapingFocus           = In.F32();
                L.EnableColorTemperature = In.U8() & 1;
                L.Normalize              = In.U8() & 1;
                pWriter->SetLight(E, L);
                break;
            }
            case 9:
            {
                const RadientEntityID E = Pick(In);
                RadientMeshComponent  M;
                M.pMesh = (In.U8() & 1) ? pMesh.RawPtr() : nullptr;
                pWriter->SetMesh(E, M);
                break;
            }
            case 10:
            {
                const RadientEntityID        E = Pick(In);
                RadientMeshRendererComponent R;
                R.VisibilityMask = In.U64();
                R.PrimitiveIndex = In.U32();
                pWriter->SetMeshRenderer(E, R);
                break;
            }
            case 11:
            {
                const RadientEntityID E = Pick(In);
                pWriter->RemoveComponent(E, static_cast<RadientComponentTypeID>(In.U32()));
                break;
            }
            case 12:
            {
                const RadientEntityID E = Pick(In);
                RadientMaterialBindingsComponent B; // no bindings: only the count / null-array validation
                B.BindingCount = In.U8() % 3;
                pWriter->SetMaterialBindings(E, B);
                break;
            }
            default: pWriter->CommitChanges(); break;
        }
    }
    pWriter->CommitChanges();
    return 0;
}

#endif

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* Data, size_t Size)
{
    if (Size < 8)
        return -1;
    RefCntAutoPtr<IThreadPool> pPool{CreateThreadPool(ThreadPoolCreateInfo{0})};

    RadientEngineCreateInfo EngineCI;
    EngineCI.pThreadPool = pPool;
    RefCntAutoPtr<IRadientEngine> pEngine;
    if (CreateRadientEngine(EngineCI, pEngine.GetAddressOfEmpty()) != RADIENT_STATUS_OK)
        return -1;
    RefCntAutoPtr<IRadientAssetManager> pManager;
    if (pEngine->GetAssetManager(pManager.GetAddressOfEmpty()) != RADIENT_STATUS_OK)
        return -1;

    Reader In{Data, Size};
#if defined(FUZZ_KIND_MESH)
    return FuzzMesh(*pManager, *pPool, In);
#else
    return FuzzSceneOps(*pEngine, *pManager, *pPool, In);
#endif
}
