// Known-answer checks for the code the fuzz targets reach: Radient's OBJ and glTF importers and its texture
// loader, driven through the public asset-manager API with an in-memory resolver. Prints one
// "PASS <name>" / "FAIL <name>" line per check; mayhem/test.sh counts them.
#include <cstdio>
#include <string>
#include <vector>

#include "RadientEngine.h"
#include "RadientTestAssetHelpers.hpp"
#include "ThreadPool.hpp"

using namespace Diligent;
using namespace Diligent::Testing;

namespace
{

int g_Failed = 0;

void Check(bool Ok, const char* Name)
{
    std::printf("%s %s\n", Ok ? "PASS" : "FAIL", Name);
    if (!Ok)
        ++g_Failed;
}

struct Env
{
    RefCntAutoPtr<IThreadPool>              pPool{CreateThreadPool(ThreadPoolCreateInfo{0})};
    RefCntAutoPtr<TestRadientAssetResolver> pResolver{MakeNewRCObj<TestRadientAssetResolver>()()};
    RefCntAutoPtr<IRadientEngine>           pEngine;
    RefCntAutoPtr<IRadientAssetManager>     pManager;

    Env()
    {
        RadientEngineCreateInfo CI;
        CI.pThreadPool           = pPool;
        CI.Assets.pAssetResolver = pResolver;
        CreateRadientEngine(CI, pEngine.GetAddressOfEmpty());
        pEngine->GetAssetManager(pManager.GetAddressOfEmpty());
    }

    void Add(const char* Name, const std::string& Text)
    {
        pResolver->AddAsset(Name, std::string{"memory://"} + Name, std::vector<Uint8>(Text.begin(), Text.end()));
    }
    void Add(const char* Name, const Uint8* pData, size_t Size)
    {
        pResolver->AddAsset(Name, std::string{"memory://"} + Name, std::vector<Uint8>(pData, pData + Size));
    }

    RADIENT_STATUS Wait(IRadientAsset* pAsset)
    {
        while (GetRadientAssetLoadStatus(pAsset) == RADIENT_STATUS_PENDING)
        {
            if (!pPool->ProcessTask(0, false))
                break;
        }
        return GetRadientAssetLoadStatus(pAsset);
    }

    RefCntAutoPtr<IRadientSceneAsset> LoadScene(const char* URI)
    {
        RadientSceneLoadInfo LI;
        LI.URI = URI;
        RefCntAutoPtr<IRadientSceneAsset> pScene;
        pManager->LoadScene(LI, pScene.GetAddressOfEmpty());
        return pScene;
    }
};

void CheckBounds(IRadientSceneAsset* pScene, const char* Name, float MaxX, float MaxY, float MaxZ)
{
    IRadientMeshAsset* pMesh = nullptr; // borrowed from the scene asset (GetMeshes does not AddRef)
    Uint32             Count = 0;
    const bool         Got   = pScene->GetMeshes(0, 1, &pMesh, Count) == RADIENT_STATUS_OK && Count == 1 && pMesh != nullptr;
    bool               Ok    = Got;
    if (Got)
    {
        const RadientBounds& B = pMesh->GetDesc().LocalBounds;
        Ok                     = B.Min.x == 0 && B.Min.y == 0 && B.Min.z == 0 && B.Max.x == MaxX && B.Max.y == MaxY && B.Max.z == MaxZ;
    }
    Check(Ok, Name);
}

} // namespace

int main()
{
    {
        // A unit quad (two triangles after triangulation) in the XY plane.
        Env E;
        E.Add("quad.obj", "v 0 0 0\nv 2 0 0\nv 2 3 0\nv 0 3 0\nf 1 2 3 4\n");
        auto pScene = E.LoadScene("quad.obj");
        Check(pScene && E.Wait(pScene) == RADIENT_STATUS_OK, "obj quad loads");
        if (pScene && GetRadientAssetLoadStatus(pScene) == RADIENT_STATUS_OK)
        {
            Check(pScene->GetDesc().MeshCount == 1, "obj quad has one mesh");
            CheckBounds(pScene, "obj quad bounds are (0,0,0)-(2,3,0)", 2, 3, 0);
        }
    }
    {
        // A malformed face index must be rejected, not loaded.
        Env E;
        E.Add("bad.obj", "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 99\n");
        auto pScene = E.LoadScene("bad.obj");
        Check(!pScene || E.Wait(pScene) != RADIENT_STATUS_OK, "obj with out-of-range face index fails to load");
    }
    {
        Env E;
        const std::string Gltf =
            R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],"nodes":[{"mesh":0}],)"
            R"("meshes":[{"primitives":[{"attributes":{"POSITION":0}}]}],)"
            R"("accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[0,0,0],"max":[1,1,0]}],)"
            R"("bufferViews":[{"buffer":0,"byteLength":36}],)"
            R"("buffers":[{"byteLength":36,"uri":"data:application/octet-stream;base64,AAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAgD8AAAAA"}]})";
        E.Add("tri.gltf", Gltf);
        auto pScene = E.LoadScene("tri.gltf");
        Check(pScene && E.Wait(pScene) == RADIENT_STATUS_OK, "gltf triangle loads");
        if (pScene && GetRadientAssetLoadStatus(pScene) == RADIENT_STATUS_OK)
        {
            Check(pScene->GetDesc().MeshCount == 1, "gltf triangle has one mesh");
            CheckBounds(pScene, "gltf triangle bounds are (0,0,0)-(1,1,0)", 1, 1, 0);
        }
    }
    {
        Env E;
        E.Add("white.png", WhitePng.data(), WhitePng.size());
        RadientTextureLoadInfo LI;
        LI.URI = "white.png";
        RefCntAutoPtr<IRadientTextureAsset> pTex;
        E.pManager->LoadTexture(LI, pTex.GetAddressOfEmpty());
        Check(pTex && E.Wait(pTex) == RADIENT_STATUS_OK, "png texture loads");
        if (pTex && GetRadientAssetLoadStatus(pTex) == RADIENT_STATUS_OK)
            Check(pTex->GetDesc().Width == 1 && pTex->GetDesc().Height == 1, "png texture is 1x1");
    }
    {
        Env E;
        const Uint8 Garbage[] = {1, 2, 3, 4, 5, 6, 7, 8};
        E.Add("junk.png", Garbage, sizeof(Garbage));
        RadientTextureLoadInfo LI;
        LI.URI = "junk.png";
        RefCntAutoPtr<IRadientTextureAsset> pTex;
        E.pManager->LoadTexture(LI, pTex.GetAddressOfEmpty());
        Check(!pTex || E.Wait(pTex) != RADIENT_STATUS_OK, "garbage png fails to load");
    }
    return g_Failed == 0 ? 0 : 1;
}
