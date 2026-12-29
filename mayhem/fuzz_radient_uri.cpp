// libFuzzer harness for Radient's URI handling: ResolveAssetLocation() of the built-in filesystem and
// HTTP(S) asset resolvers (URI parsing, relative-reference resolution against a BaseURI, fragment removal,
// path canonicalisation). Resolution does no I/O, so no file is opened and no network is touched. The
// resolvers keep no per-request state, so they are created once.
//   input: first byte selects the resolver; the rest is "URI\0BaseURI" (BaseURI optional).
#include <cstdint>
#include <cstring>
#include <string>

#include "RadientAssetResolver.h"
#include "RefCntAutoPtr.hpp"

using namespace Diligent;

namespace
{
RefCntAutoPtr<IRadientAssetResolver> g_Filesystem;
RefCntAutoPtr<IRadientAssetResolver> g_Network;
} // namespace

extern "C" int LLVMFuzzerInitialize(int*, char***)
{
    RadientFilesystemAssetResolverCreateInfo FsCI;
    CreateRadientFilesystemAssetResolver(FsCI, g_Filesystem.GetAddressOfEmpty());
    RadientNetworkAssetResolverCreateInfo NetCI;
    CreateRadientNetworkAssetResolver(NetCI, g_Network.GetAddressOfEmpty());
    return 0;
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* Data, size_t Size)
{
    if (Size < 1 || !g_Filesystem || !g_Network)
        return -1;
    IRadientAssetResolver* pResolver = (Data[0] & 1) ? g_Network.RawPtr() : g_Filesystem.RawPtr();
    ++Data;
    --Size;

    const uint8_t*    pNul = static_cast<const uint8_t*>(std::memchr(Data, 0, Size));
    const size_t      UriSize = pNul != nullptr ? static_cast<size_t>(pNul - Data) : Size;
    const std::string URI{reinterpret_cast<const char*>(Data), UriSize};
    std::string       Base;
    if (pNul != nullptr)
        Base.assign(reinterpret_cast<const char*>(pNul + 1), Size - UriSize - 1);

    RadientAssetResolveInfo Info;
    Info.URI     = URI.c_str();
    Info.BaseURI = pNul != nullptr ? Base.c_str() : nullptr;
    RefCntAutoPtr<IRadientAssetLocation> pLocation;
    if (pResolver->ResolveAssetLocation(Info, pLocation.GetAddressOfEmpty()) == RADIENT_STATUS_OK && pLocation)
    {
        // The canonical location is never null for a successful resolution (interface contract).
        volatile size_t Len = std::strlen(pLocation->GetLocation());
        (void)Len;
    }
    return 0;
}
