The OpenXR API headers the VR mode (gpu/vk/vk_xr.cpp) is compiled against, under the Apache License 2.0 OR MIT
(LICENSE). Unmodified. Only the headers are here. (Triforce VR) On Windows, Khronos's own build of the loader of the same
release (`openxr_loader.dll`, Apache License 2.0) is downloaded at build time from Khronos's GitHub release, checked
against its SHA-256, and put beside the game with its license text (`scripts/openxr_loader.py`); it is never committed.
On Linux the system's `libopenxr_loader.so.1` is opened when the game starts with VR on.

- include/openxr/: from https://github.com/KhronosGroup/OpenXR-SDK (tag release-1.1.61), include/openxr/, and LICENSE.

sha256 of the files:
942d4756dbea43288df8ca722e6b4e704b83f5593c819676d096c87bd67c7f51  include/openxr/openxr.h
7644950c7ca7fbeff2498c945b808836ec1d146630f823c7a18843bc1b2ce97b  include/openxr/openxr_loader_negotiation.h
a458ba5777415f2de518fdcdcc87fcf8651ba0468c9f69a101378672aad80946  include/openxr/openxr_platform_defines.h
f17e6d752e0065ede9f2a4c8932155acff96462306a2468a67a6ad77484641d8  include/openxr/openxr_platform.h
99cd2055e4cc2f1569866c7b3539683d0aa9278fca502739729f2411a5232b8e  include/openxr/openxr_reflection.h
587c8fb806f70d5d87643c64068ff0fe6ae57a589bb69252679f4871bc7f91e6  include/openxr/openxr_reflection_parent_structs.h
9c8a8f078eefb6be372afc25285123edfa39b589bb5072ed89e5c230b0217250  include/openxr/openxr_reflection_structs.h
cfc7749b96f63bd31c3c42b5c471bf756814053e847c10f3eb003417bc523d30  LICENSE
