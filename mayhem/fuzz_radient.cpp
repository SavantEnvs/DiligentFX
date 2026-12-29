// libFuzzer harness for Radient's untrusted-input importers, through the public asset-manager API.
// One source, four targets selected by FUZZ_KIND_*:
//   OBJ     LoadScene("model.obj")     input = OBJ text, optionally followed by '\0' + MTL text
//   GLTF    LoadScene("scene.gltf")    input = glTF JSON, optionally followed by '\0' + a .bin buffer
//   GLB     LoadScene("scene.glb")     input = binary glTF
//   TEXTURE LoadTexture("image.<ext>") first byte picks the extension, the rest is the encoded image
// Everything is served from an in-memory resolver, the engine is CPU-only (no graphics backend), and the
// thread pool has no worker threads: the harness runs queued tasks itself, so an input is deterministic and
// independent of every other input (a fresh engine per input).
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "RadientEngine.h"
#include "RadientTestAssetHelpers.hpp"
#include "ThreadPool.hpp"

using namespace Diligent;
using namespace Diligent::Testing;

namespace
{

void Drain(IThreadPool& Pool, IRadientAsset* pAsset)
{
    // Run queued tasks on this thread until the asset leaves PENDING or there is nothing left to run.
    while (GetRadientAssetLoadStatus(pAsset) == RADIENT_STATUS_PENDING)
    {
        if (!Pool.ProcessTask(0, false))
            break;
    }
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* Data, size_t Size)
{
    RefCntAutoPtr<IThreadPool> pPool{CreateThreadPool(ThreadPoolCreateInfo{0})};
    RefCntAutoPtr<TestRadientAssetResolver> pResolver{MakeNewRCObj<TestRadientAssetResolver>()()};

    auto AddAsset = [&](const char* Name, const uint8_t* pData, size_t Len) {
        pResolver->AddAsset(Name, std::string{"memory://"} + Name, std::vector<Uint8>(pData, pData + Len));
    };

    RadientEngineCreateInfo EngineCI;
    EngineCI.pThreadPool           = pPool;
    EngineCI.Assets.pAssetResolver = pResolver;
    RefCntAutoPtr<IRadientEngine> pEngine;
    if (CreateRadientEngine(EngineCI, pEngine.GetAddressOfEmpty()) != RADIENT_STATUS_OK)
        return -1;
    RefCntAutoPtr<IRadientAssetManager> pManager;
    if (pEngine->GetAssetManager(pManager.GetAddressOfEmpty()) != RADIENT_STATUS_OK)
        return -1;

#if defined(FUZZ_KIND_TEXTURE)
    if (Size < 2)
        return -1;
    static const char* const Names[] = {"image.png", "image.jpg", "image.dds", "image.ktx", "image.ktx2", "image.tga", "image.bmp", "image.tiff"};
    const char*              Name    = Names[Data[0] % (sizeof(Names) / sizeof(Names[0]))];
    AddAsset(Name, Data + 1, Size - 1);
    RadientTextureLoadInfo LoadInfo;
    LoadInfo.URI = Name;
    RefCntAutoPtr<IRadientTextureAsset> pTexture;
    const RADIENT_STATUS                Status = pManager->LoadTexture(LoadInfo, pTexture.GetAddressOfEmpty());
    if (Status != RADIENT_STATUS_PENDING && Status != RADIENT_STATUS_OK)
        return 0;
    if (pTexture)
        Drain(*pPool, pTexture);
#else
    // Split the input at the first NUL: primary document, then an optional companion file.
    const uint8_t* pNul     = static_cast<const uint8_t*>(std::memchr(Data, 0, Size));
    const size_t   MainSize = pNul != nullptr ? static_cast<size_t>(pNul - Data) : Size;
#    if defined(FUZZ_KIND_OBJ)
    const char* Name = "model.obj";
    AddAsset(Name, Data, MainSize);
    if (pNul != nullptr)
        AddAsset("model.mtl", pNul + 1, Size - MainSize - 1);
#    elif defined(FUZZ_KIND_GLTF)
    const char* Name = "scene.gltf";
    AddAsset(Name, Data, MainSize);
    if (pNul != nullptr)
    {
        AddAsset("scene.bin", pNul + 1, Size - MainSize - 1);
        AddAsset("image.png", pNul + 1, Size - MainSize - 1);
    }
#    else
    const char* Name = "scene.glb";
    AddAsset(Name, Data, Size);
#    endif

    RadientSceneLoadInfo LoadInfo;
    LoadInfo.URI = Name;
    RefCntAutoPtr<IRadientSceneAsset> pScene;
    const RADIENT_STATUS              Status = pManager->LoadScene(LoadInfo, pScene.GetAddressOfEmpty());
    if (Status != RADIENT_STATUS_PENDING && Status != RADIENT_STATUS_OK)
        return 0;
    if (!pScene)
        return 0;
    Drain(*pPool, pScene);
    if (GetRadientAssetLoadStatus(pScene) != RADIENT_STATUS_OK)
        return 0;

    // A loaded scene: instantiate it, as an application does.
    RefCntAutoPtr<IRadientScene> pRadientScene;
    if (pEngine->CreateScene({}, pRadientScene.GetAddressOfEmpty()) != RADIENT_STATUS_OK)
        return 0;
    RefCntAutoPtr<IRadientSceneWriter> pWriter;
    if (pEngine->CreateSceneWriter(pRadientScene, pWriter.GetAddressOfEmpty()) != RADIENT_STATUS_OK)
        return 0;
    RefCntAutoPtr<IRadientSceneImporter> pImporter;
    if (pEngine->CreateSceneImporter(pWriter, pImporter.GetAddressOfEmpty()) != RADIENT_STATUS_OK)
        return 0;
    RadientSceneInstantiateInfo InstInfo;
    RadientEntityID             Root = InvalidRadientEntityID;
    pImporter->InstantiateScene(pScene, InstInfo, Root);
    pImporter->ProcessPendingImports();
#endif
    return 0;
}
