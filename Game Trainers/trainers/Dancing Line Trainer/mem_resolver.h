// mem_resolver.h - in-process IL2CPP resolver for the protected Dancing Line build.
// The il2cpp API exports are obfuscated and metadata-touching calls fail off-thread,
// so we resolve everything by direct memory reads of the live runtime structures.
//
// It relies on the struct layout below and on plaintext names, and on nothing that belongs to one
// build: no export name, address or assembly name.
//
// Verified on Unity 2021.3.45f2 / il2cpp metadata v29 (x64):
//   Il2CppImage : name@0x00, nameNoExt@0x08, stride 0x48
//   Il2CppClass : image@0x00, name@0x10, namespace@0x18, parent@0x58, itself@0x78, fields@0x80,
//                 methods@0x98, method_count@0x11C(u16), field_count@0x120(u16)
//   MethodInfo  : methodPointer@0x00, name@0x18, klass@0x20, parameters_count@0x52(u8)
//   FieldInfo   : name@0x00, type@0x08, parent@0x10, offset@0x18(u32), stride 0x20
#pragma once

#include <windows.h>
#include <psapi.h>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>
#include <unordered_map>
#include <utility>

namespace MemRes
{
    // ---- struct offsets ----
    constexpr uintptr_t IMG_NAME = 0x00, IMG_NAMENOEXT = 0x08, IMG_STRIDE = 0x48;
    constexpr uintptr_t CLS_IMAGE = 0x00, CLS_NAME = 0x10, CLS_NS = 0x18, CLS_PARENT = 0x58,
                        CLS_SELF = 0x78, CLS_FIELDS = 0x80, CLS_METHODS = 0x98, CLS_STATIC_FIELDS = 0xB8,
                        CLS_METHOD_COUNT = 0x11C, CLS_FIELD_COUNT = 0x120;
    constexpr uintptr_t MI_PTR = 0x00, MI_NAME = 0x18, MI_KLASS = 0x20, MI_PARAMS = 0x30, MI_PARAMCOUNT = 0x52;
    constexpr uintptr_t FI_NAME = 0x00, FI_OFFSET = 0x18, FI_STRIDE = 0x20;
    constexpr int IL2CPP_TYPE_I4 = 0x08; // Il2CppTypeEnum

    inline uintptr_t g_gaBase = 0, g_gaEnd = 0;
    inline std::vector<std::pair<uintptr_t, std::string>> g_images; // every loaded image, in address order
    // full key "namespace|name" -> klass ; also bare "name" -> klass (first wins)
    inline std::unordered_map<std::string, void *> g_classes;

    inline bool Readable(const void *p, size_t n = 1)
    {
        if (!p) return false;
        MEMORY_BASIC_INFORMATION mbi{};
        if (!VirtualQuery(p, &mbi, sizeof(mbi))) return false;
        if (mbi.State != MEM_COMMIT || (mbi.Protect & PAGE_GUARD)) return false;
        DWORD pr = mbi.Protect & 0xff;
        if (!(pr == PAGE_READONLY || pr == PAGE_READWRITE || pr == PAGE_WRITECOPY ||
              pr == PAGE_EXECUTE_READ || pr == PAGE_EXECUTE_READWRITE || pr == PAGE_EXECUTE_WRITECOPY))
            return false;
        return (uintptr_t)p + n <= (uintptr_t)mbi.BaseAddress + mbi.RegionSize;
    }

    template <class T> inline T Read(uintptr_t a) { T v{}; if (Readable((void *)a, sizeof(T))) std::memcpy(&v, (void *)a, sizeof(T)); return v; }
    inline void *Ptr(uintptr_t a) { return Read<void *>(a); }

    inline bool IsPlainName(const char *s, int maxLen = 200)
    {
        for (int i = 0; i < maxLen; ++i)
        {
            // one query covers the rest of the page the character is on
            if ((i == 0 || ((uintptr_t)(s + i) & 0xfff) == 0) && !Readable(s + i, 1)) return false;
            unsigned char c = (unsigned char)s[i];
            if (c == 0) return i > 0;
            if (c < 0x20 || c > 0x7e) return false;
        }
        return false;
    }
    inline bool InGameAssembly(void *p)
    {
        auto a = (uintptr_t)p;
        return g_gaBase && a >= g_gaBase && a < g_gaEnd;
    }

    inline bool InitModuleRange()
    {
        HMODULE m = GetModuleHandleA("GameAssembly.dll");
        if (!m) return false;
        MODULEINFO mi{};
        if (!GetModuleInformation(GetCurrentProcess(), m, &mi, sizeof(mi))) return false;
        g_gaBase = (uintptr_t)mi.lpBaseOfDll;
        g_gaEnd = g_gaBase + mi.SizeOfImage;
        return true;
    }

    // The name of the image at img ("Assembly-CSharp.dll"), or null when there is no image there.
    inline const char *ImageName(uintptr_t img)
    {
        if (!Readable((void *)img, IMG_STRIDE)) return nullptr;
        const char *name = (const char *)Ptr(img + IMG_NAME), *noExt = (const char *)Ptr(img + IMG_NAMENOEXT);
        if (!IsPlainName(name) || !IsPlainName(noExt)) return nullptr;
        const size_t n = std::strlen(noExt);
        if (std::strncmp(name, noExt, n) != 0) return nullptr;
        return name[n] == 0 || std::strcmp(name + n, ".dll") == 0 ? name : nullptr;
    }

    // All images sit in one array, and GameAssembly.dll's globals point into it (the table itself,
    // and the corlib image). Finds such a global, then walks the array both ways.
    inline bool FindImages()
    {
        g_images.clear();
        const auto *dos = (const IMAGE_DOS_HEADER *)g_gaBase;
        const auto *nt = (const IMAGE_NT_HEADERS *)(g_gaBase + dos->e_lfanew);
        const IMAGE_SECTION_HEADER *sec = IMAGE_FIRST_SECTION(nt);
        for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i)
        {
            if (!(sec[i].Characteristics & IMAGE_SCN_MEM_WRITE)) continue;
            const uintptr_t begin = g_gaBase + sec[i].VirtualAddress, end = begin + sec[i].Misc.VirtualSize;
            for (uintptr_t at = begin; at + 8 <= end; at += 8)
            {
                if ((at == begin || (at & 0xfff) == 0) && !Readable((void *)at, 8)) { at = (at | 0xfff) - 7; continue; }
                const uintptr_t v = *(const uintptr_t *)at;
                if (v < 0x10000 || (v & 7) || (v >= g_gaBase && v < g_gaEnd) || !ImageName(v)) continue;

                uintptr_t first = v;
                while (ImageName(first - IMG_STRIDE)) first -= IMG_STRIDE;
                for (uintptr_t img = first; const char *name = ImageName(img); img += IMG_STRIDE)
                    g_images.emplace_back(img, name);
                if (g_images.size() > 1) return true;
                g_images.clear();
            }
        }
        return false;
    }

    inline std::string Key(const char *ns, const char *name)
    {
        return std::string(ns ? ns : "") + "|" + (name ? name : "");
    }

    // Every class starts with the pointer to its image, so one pass over the heap for pointers into
    // the image array finds them all. All images are taken, not just the game's scripts: the game
    // moves its own classes between assemblies (version 1.1 moved UpdateLoopHandler and eint from
    // Assembly-CSharp to DLCE.Core).
    inline int BuildClassMap()
    {
        g_classes.clear();
        const uintptr_t lo = g_images.front().first, hi = g_images.back().first;
        std::vector<uintptr_t> game, other; // the game's scripts go in first, so they win a bare name

        SYSTEM_INFO si{}; GetSystemInfo(&si);
        uintptr_t a = (uintptr_t)si.lpMinimumApplicationAddress, maxA = (uintptr_t)si.lpMaximumApplicationAddress;
        std::vector<uint64_t> buf(4 * 1024 * 1024 / 8);
        while (a < maxA)
        {
            MEMORY_BASIC_INFORMATION mbi{};
            if (!VirtualQuery((void *)a, &mbi, sizeof(mbi))) break;
            const uintptr_t base = (uintptr_t)mbi.BaseAddress, next = base + mbi.RegionSize;
            const DWORD pr = mbi.Protect & 0xff;
            if (mbi.State == MEM_COMMIT && mbi.Type != MEM_IMAGE && !(mbi.Protect & PAGE_GUARD) &&
                (pr == PAGE_READWRITE || pr == PAGE_READONLY || pr == PAGE_WRITECOPY))
                for (uintptr_t at = base; at < next; at += buf.size() * 8)
                {
                    const size_t want = next - at < buf.size() * 8 ? next - at : buf.size() * 8;
                    SIZE_T got = 0;
                    if (!ReadProcessMemory(GetCurrentProcess(), (void *)at, buf.data(), want, &got)) break;
                    for (size_t i = 0; i < got / 8; ++i)
                    {
                        const uint64_t v = buf[i];
                        if (v < lo || v > hi || (v - lo) % IMG_STRIDE) continue;
                        const uintptr_t klass = at + i * 8;
                        if ((uintptr_t)Ptr(klass + CLS_SELF) != klass) continue; // a class points at itself
                        const bool script = g_images[(v - lo) / IMG_STRIDE].second.rfind("Assembly-CSharp", 0) == 0;
                        (script ? game : other).push_back(klass);
                    }
                }
            if (next <= a) break;
            a = next;
        }

        int count = 0;
        for (const auto *found : {&game, &other})
            for (uintptr_t klass : *found)
            {
                const char *name = (const char *)Ptr(klass + CLS_NAME);
                const char *ns = (const char *)Ptr(klass + CLS_NS);
                if (!IsPlainName(name)) continue;
                g_classes.emplace(Key(IsPlainName(ns) ? ns : "", name), (void *)klass); // first writer wins
                g_classes.emplace(Key("", name), (void *)klass);                        // bare-name fallback
                ++count;
            }
        return count;
    }

    inline bool Init()
    {
        return InitModuleRange() && FindImages() && BuildClassMap() > 0;
    }

    // Singleton instance from a static field: scan the static_fields of the class AND its
    // bases for a slot holding an object whose klass == the leaf class. Walking the hierarchy
    // matters for MonoSingleton<T>-style bases, where the `instance` field lives on the base
    // (its own generic-instantiation static storage). Reliable (small, class-specific regions).
    inline void *GetSingleton(void *leafKlass)
    {
        if (!leafKlass) return nullptr;
        void *klass = leafKlass;
        while (Readable(klass, 0x130))
        {
            void *sf = Read<void *>((uintptr_t)klass + CLS_STATIC_FIELDS);
            if (Readable(sf, 8))
                for (int i = 0; i < 256; ++i)
                {
                    void *cand = Read<void *>((uintptr_t)sf + (uintptr_t)i * 8);
                    if (Readable(cand, 0x10) && Read<void *>((uintptr_t)cand) == leafKlass)
                        return cand;
                }
            klass = Read<void *>((uintptr_t)klass + CLS_PARENT);
        }
        return nullptr;
    }

    // type enum of parameter `idx` of a MethodInfo (MI_PARAMS -> array of Il2CppType*)
    inline int ParamTypeEnum(void *mi, int idx)
    {
        void *params = Read<void *>((uintptr_t)mi + MI_PARAMS);
        if (!Readable(params, (size_t)(idx + 1) * 8)) return -1;
        void *t = Read<void *>((uintptr_t)params + (uintptr_t)idx * 8);
        if (!Readable(t, 0x10)) return -1;
        return (Read<uint32_t>((uintptr_t)t + 8) >> 16) & 0xff;
    }

    // FindMethodInfo, additionally requiring parameter 0 to have a given type enum
    // (used to pick op_Implicit(int)->eint among the op_Implicit overloads).
    inline void *FindMethodInfoP0(void *klass, const char *name, int paramCount, int p0type)
    {
        while (Readable(klass, 0x130))
        {
            void **methods = (void **)Read<void *>((uintptr_t)klass + CLS_METHODS);
            uint16_t mc = Read<uint16_t>((uintptr_t)klass + CLS_METHOD_COUNT);
            if (methods && mc && mc < 4096 && Readable(methods, (size_t)mc * 8))
                for (int i = 0; i < mc; ++i)
                {
                    void *mi = methods[i];
                    if (!Readable(mi, 0x58)) continue;
                    const char *mn = (const char *)Read<void *>((uintptr_t)mi + MI_NAME);
                    if (!IsPlainName(mn) || std::strcmp(mn, name) != 0) continue;
                    if (paramCount >= 0 && Read<uint8_t>((uintptr_t)mi + MI_PARAMCOUNT) != paramCount) continue;
                    if (ParamTypeEnum(mi, 0) != p0type) continue;
                    if (InGameAssembly(Read<void *>((uintptr_t)mi + MI_PTR))) return mi;
                }
            klass = Read<void *>((uintptr_t)klass + CLS_PARENT);
        }
        return nullptr;
    }

    inline void *GetClass(const char *ns, const char *name)
    {
        if (auto it = g_classes.find(Key(ns, name)); it != g_classes.end()) return it->second;
        if (auto it = g_classes.find(Key("", name)); it != g_classes.end()) return it->second;
        return nullptr;
    }

    // method pointer by name (+ optional exact paramcount; -1 = any), walking parents
    inline void *FindMethodPtr(void *klass, const char *name, int paramCount = -1)
    {
        while (Readable(klass, 0x130))
        {
            void **methods = (void **)Read<void *>((uintptr_t)klass + CLS_METHODS);
            uint16_t mc = Read<uint16_t>((uintptr_t)klass + CLS_METHOD_COUNT);
            if (methods && mc && mc < 4096 && Readable(methods, (size_t)mc * 8))
                for (int i = 0; i < mc; ++i)
                {
                    void *mi = methods[i];
                    if (!Readable(mi, 0x58)) continue;
                    const char *mn = (const char *)Read<void *>((uintptr_t)mi + MI_NAME);
                    if (!IsPlainName(mn) || std::strcmp(mn, name) != 0) continue;
                    if (paramCount >= 0 && Read<uint8_t>((uintptr_t)mi + MI_PARAMCOUNT) != paramCount) continue;
                    void *ptr = Read<void *>((uintptr_t)mi + MI_PTR);
                    if (InGameAssembly(ptr)) return ptr;
                }
            klass = Read<void *>((uintptr_t)klass + CLS_PARENT);
        }
        return nullptr;
    }

    // raw MethodInfo* (needed as the trailing arg for il2cpp method thunks)
    inline void *FindMethodInfo(void *klass, const char *name, int paramCount = -1)
    {
        while (Readable(klass, 0x130))
        {
            void **methods = (void **)Read<void *>((uintptr_t)klass + CLS_METHODS);
            uint16_t mc = Read<uint16_t>((uintptr_t)klass + CLS_METHOD_COUNT);
            if (methods && mc && mc < 4096 && Readable(methods, (size_t)mc * 8))
                for (int i = 0; i < mc; ++i)
                {
                    void *mi = methods[i];
                    if (!Readable(mi, 0x58)) continue;
                    const char *mn = (const char *)Read<void *>((uintptr_t)mi + MI_NAME);
                    if (!IsPlainName(mn) || std::strcmp(mn, name) != 0) continue;
                    if (paramCount >= 0 && Read<uint8_t>((uintptr_t)mi + MI_PARAMCOUNT) != paramCount) continue;
                    if (InGameAssembly(Read<void *>((uintptr_t)mi + MI_PTR))) return mi;
                }
            klass = Read<void *>((uintptr_t)klass + CLS_PARENT);
        }
        return nullptr;
    }

    inline int FindFieldOffset(void *klass, const char *name)
    {
        while (Readable(klass, 0x130))
        {
            uintptr_t fields = (uintptr_t)Read<void *>((uintptr_t)klass + CLS_FIELDS);
            uint16_t fc = Read<uint16_t>((uintptr_t)klass + CLS_FIELD_COUNT);
            if (fields && fc && fc < 4096)
                for (int i = 0; i < fc; ++i)
                {
                    uintptr_t fi = fields + (uintptr_t)i * FI_STRIDE;
                    const char *fn = (const char *)Read<void *>(fi + FI_NAME);
                    if (IsPlainName(fn) && std::strcmp(fn, name) == 0)
                        return (int)Read<uint32_t>(fi + FI_OFFSET);
                }
            klass = Read<void *>((uintptr_t)klass + CLS_PARENT);
        }
        return -1;
    }
}
