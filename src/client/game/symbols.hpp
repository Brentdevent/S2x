#pragma once

#include "structs.hpp"
#include "loader/component_loader.hpp"

#define WEAK __declspec(selectany)

namespace game
{
	WEAK symbol<void(const char* text, int max_chars, const Font_s* font, int unk0, int unk1, int pixel_h, 
		float pos_x, float pos_y, float scale_x, float scale_y, float rotation, const float* color, const void* glowStyle)> R_AddCmdDrawText{ 0x8BA480, 0x639430 };
	WEAK symbol<Font_s*(const char* name, int size)> R_RegisterFont{ 0x893D90, 0x612EB0 };

	WEAK symbol<Material*(const char* material)> Material_RegisterHandle{ 0x8AC5F0, 0x62B0E0 };

	WEAK symbol<void*(const char* text, int maxChars, Font_s* font, uint8_t unk0, uint8_t unk1, int fontHeight, float x, float y, float xScale, float yScale, 
		float rotation, const float* color, uint16_t styleFlags, float glowAlpha, int cursorPos, char cursor, const void* glowStyle)> AddBaseDrawTextCmd{ 0x8B80C0, 0x637510 };

	// 4th and 5th parameters are always 0, names are guessed.
	WEAK symbol<float(const char* text, int maxChars, Font_s* font, uint8_t iconFontIndex, uint8_t iconFontFlags)> R_TextWidth{ 0x894240, 0x613360 };
	WEAK symbol<float(const char* text, int maxChars, Font_s* font, uint8_t iconFontIndex, uint8_t iconFontFlags,
		unsigned int pixelHeight, float tracking, int glyphFlags)> R_TextWidthWithFlags{ 0x8945F0, 0x613720 };
	WEAK symbol<int(Font_s* font)> R_GetFontHeight{ 0x763500, 0x4CC130 };
	WEAK symbol<void*(int style)> R_Font_GetLegacyFontStyle{ 0x893A90, 0x612BB0 };
	WEAK symbol<void(float x, float y, float width, float height, float s0, float t0, float s1, float t1,
		const float* color, Material* material)> R_AddCmdDrawStretchPic{ 0x8B9A00, 0x638AB0 };

	WEAK symbol<void()> R_SyncRenderThread{ 0x8BD1F0 };
	WEAK symbol<void(const LocalClientNum_t localClientNum)> R_ClearSceneView{ 0xE6E10 };
	WEAK symbol<void()> R_InitDrawMethod{ 0x888760 };
	WEAK symbol<void()> R_UpdateFrontEndDvarOptions{ 0x8BDBE0 };

#define R_AddCmdDrawTextWithCursor(TXT, MC, F, X, Y, XS, YS, R, C, S, CP, CC) \
	game::AddBaseDrawTextCmd( \
		TXT, MC, F, \
		0, 0, game::R_GetFontHeight(F), \
		X, Y, XS, YS, R, C, \
		static_cast<uint16_t>(S), \
		0.0f, \
		CP, CC, \
		nullptr \
	)
	
	WEAK symbol<void()> Com_InitDvars{ 0x93260 };
	WEAK symbol<void()> Com_Quit_f{ 0x9A130, 0x471D30 };
	WEAK symbol<void()> j_Com_Quit_f{ 0x78A5E0, 0x4E9AF0 };
	WEAK symbol<void()> SV_FastRestart_f{ 0x6D6BA0, 0x5885D0 };
	WEAK symbol<void()> Cbuf_AddServerText_f{ 0x64A1A0, 0x464E60 };

	WEAK symbol<int(const char* name)> Key_StringToKeynum{ 0x45FD70, 0x266BE0 };
	WEAK symbol<const char*(int key, int localized, int controller)> Key_KeynumToString{ 0x45F950, 0x266710 };
	WEAK symbol<int(const char* command)> Key_GetBindingForCmd{ 0x64B460, 0x465990 };
	WEAK symbol<void(int local_client, int action, int key, int release)> CL_ExecuteKey{ 0x72990, 0x260750 };
	WEAK symbol<std::int64_t(std::int64_t file, const char* format, ...)> FS_Printf{ 0x756A90, 0x4BF890 };

	WEAK symbol<void(const int critical_section)> RtlEnterCriticalSection{ 0x7729B0, 0x4DA170 };
	WEAK symbol<void(const int critical_section)> RtlLeaveCriticalSection{ 0x772A20, 0x4DA1E0 };

	WEAK symbol<dvar_t*(const char* dvarName, bool value, DvarFlags flags)> Dvar_RegisterBool{ 0xB05E0, 0x4CE830 };
	WEAK symbol<dvar_t*(const char* dvarName, float value, float min, float max, DvarFlags flags)> Dvar_RegisterFloat{ 0xB0A50, 0x4CEA90 };
	WEAK symbol<dvar_t*(const char* dvarName, int value, int min, int max, DvarFlags flags)> Dvar_RegisterInt{ 0xB0C70, 0x4CEB00 };
	WEAK symbol<dvar_t*(const char* dvarName, const char* value, DvarFlags flags)> Dvar_RegisterString{ 0xB1460, 0x4CEDF0 };
	WEAK symbol<dvar_t*(const char* dvarName, DvarType type, DvarFlags flags, DvarValue* value, DvarLimits* domain)> Dvar_RegisterVariant{ 0, 0x4CEE30 };
	WEAK symbol<dvar_t*(const char* dvarName, const char* const* valueList, int defaultIndex, DvarFlags flags)> Dvar_RegisterEnum{ 0xB0970, 0x4CEA20 };
	WEAK symbol<dvar_t*(const char* dvarName, float x, float y, float min, float max, DvarFlags flags)> Dvar_RegisterVec2{ 0xB1520, 0x4CF000 };
	WEAK symbol<dvar_t*(const char* dvarName, float x, float y, float z, float min, float max, DvarFlags flags)> Dvar_RegisterVec3{ 0xB1620, 0x4CF100 };
	WEAK symbol<dvar_t*(const char* dvarName, float x, float y, float z, float w, float min, float max, DvarFlags flags)> Dvar_RegisterVec4{ 0xB1860, 0x4CF2A0 };
	WEAK symbol<dvar_t*(const char* dvarName, float x, float y, float z, float max, DvarFlags flags)> Dvar_RegisterVec3Color{ 0xB1760, 0x4CF220 };

	WEAK symbol<dvar_t*(const char* dvarName, bool value, DvarFlags flags)> Dvar_RegisterBoolProtected{ 0xB06A0 };
	WEAK symbol<dvar_t*(const char* dvarName, float value, float min, float max, DvarFlags flags)> Dvar_RegisterFloatProtected{ 0xB0B60 };
	WEAK symbol<dvar_t*(const char* dvarName, int value, int min, int max, DvarFlags flags)> Dvar_RegisterIntProtected{ 0xB0D40 };

	WEAK symbol<dvar_t*(const char* dvarName)> Dvar_FindMalleableVar{ 0xAF8E0, 0x4CDBE0 };
	WEAK symbol<void (dvar_t* dvar, DvarFlags flags)> Dvar_SetFlags{ 0xAF370 };
	WEAK symbol<void(dvar_t* dvar)> Dvar_ClearModified{ 0xAF7F0 };
	WEAK symbol<int()> Dvar_Command{ 0x664880 };

	WEAK symbol<bool(const char* dvarName)> Dvar_GetBool{ 0xAFA70 };
	WEAK symbol<float(const char* dvarName)> Dvar_GetFloat{ 0xAFBC0 };
	WEAK symbol<int(const char* dvarName)> Dvar_GetInt{ 0xAFCB0 };
	WEAK symbol<const char*(const char* dvarName)> Dvar_GetString{ 0xAFD20 };
	WEAK symbol<int64_t(const char* dvarName)> Dvar_GetInt64{ 0xAFC10 };

	WEAK symbol<const char*(dvar_t* dvar, bool decode, DvarValue* dValue)> Dvar_ValueToString{ 0xB4520, 0x4D1230 };

	WEAK symbol<dvar_t*(const char* dvarName, bool value)> Dvar_SetBoolByName{ 0xB2020 };
	WEAK symbol<dvar_t*(const char* dvarName, int value)> Dvar_SetIntByName{ 0xB2A40 };
	WEAK symbol<dvar_t*(const char* dvarName, float value)> Dvar_SetFloatByName{ 0xB2790 };
	WEAK symbol<dvar_t*(const char* dvarName, const char* value)> Dvar_SetStringByName{ 0xB3070 };

	WEAK symbol<void(const char* dvarName, const char* string)> Dvar_SetCommand{ 0xB2360 };
	WEAK symbol<void(dvar_t* dvar, bool value)> Dvar_SetBool{ 0xB1FD0 };
	WEAK symbol<void(dvar_t* dvar, float value)> Dvar_SetFloat{ 0xB2700 };
	WEAK symbol<void(dvar_t* dvar, int value)> Dvar_SetInt{ 0xB29C0, 0x4CFF10 };
	WEAK symbol<void(dvar_t* dvar, const char* value)> Dvar_SetString{ 0xB2E30 };

	WEAK symbol<bool(int* min, int* max)> CG_GetFovRange{ 0x45830, 0x23F6B0 };
	WEAK symbol<const std::byte*(int localClientNum)> CG_GetLocalClient{ 0x15330 };
	WEAK symbol<const std::byte*(int localClientNum)> CG_GetLocalClientStatic{ 0x461E0 };
	WEAK symbol<void(int localClientNum)> CG_ProcessSnapshots{ 0x43ADA0 };
	WEAK symbol<const std::byte*(int localClientNum)> CG_ReadNextSnapshot{ 0x43B580 };

	WEAK symbol<const ScreenPlacement*(const LocalClientNum_t localClientNum)> ScrPlace_GetViewPlacement{ 0x4A01B0, 0x272660 };

	WEAK symbol<bool(int localClientNum, const ScreenPlacement* placement, const float* worldPos,
		float* screenPos)> CG_WorldPosToScreenPosReal{ 0x3E6250 };

	WEAK symbol<FxSystem*(int localClientNum)> FX_GetSystem{ 0x517710 };
	WEAK symbol<void(FxSystemLock* lock)> FX_WaitEnterReadSystemLock{ 0x517F90 };
	WEAK symbol<void(FxSystemLock* lock)> FX_ExitReadSystemLock{ 0x517EA0 };

	WEAK symbol<const char*(int index)> Cmd_Argv{ 0x8D9F0 };
	WEAK symbol<void(const char* text_in)> SV_Cmd_TokenizeString{ 0x64C070, 0x4665A0 };
	WEAK symbol<void(const char* text_in)> Cmd_TokenizeString{ 0x64B970, 0x465EA0 };
	WEAK symbol<void()> SV_Cmd_EndTokenizedString{ 0x64C030, 0x466560 };
	WEAK symbol<void()> Cmd_EndTokenizedString{ 0x64AA00, 0x465410 };
	WEAK symbol<void(const char* cmdName, void(__fastcall* function)(), cmd_function_s* allocedCmd)> Cmd_AddCommandInternal{ 0x64A6B0, 0x465150 };
	WEAK symbol<void(const char* cmdName, void(__fastcall* function)(), cmd_function_s* allocedCmd)> Cmd_AddServerCommandInternal{ 0x64A720, 0x4651C0 };
	WEAK symbol<unsigned int(const char* string)> DDL_HashString{ 0x8E900 };
	WEAK symbol<unsigned int(const void* state)> DDL_GetType{ 0xA1CA40 };
	WEAK symbol<void(const void* definition, void* state, unsigned int statsGroup)> DDL_InitState{ 0x6546A0 };
	WEAK symbol<bool(const void* fromState, void* toState, int pathCount, const unsigned int* path)> DDL_MoveToPath{ 0xA1D1C0 };
	WEAK symbol<bool(int controllerIndex)> LiveStorage_DoWeHaveStats{ 0xCECE0 };
	WEAK symbol<int(int controllerIndex, const unsigned int* path, unsigned int pathCount,
		unsigned int statsGroup)> LiveStorage_PlayerDataGetIntByNameArray{ 0x18DD90 };
	WEAK symbol<const void*(unsigned int statsGroup)> LiveStorage_GetStatsGroupDDLDefinition{ 0x653FC0 };
	WEAK symbol<bool(int controllerIndex, const unsigned int* path, unsigned int pathCount, int value,
		unsigned int statsGroup)> LiveStorage_PlayerDataSetIntByNameArray{ 0x18E8B0 };
	WEAK symbol<void(int controllerIndex)> LiveStorage_StatsWriteNeeded{ 0xD4DB0 };
	WEAK symbol<char*(const char* filename, char* buffer, int size)> DB_ReadRawFile{ 0xA7330, 0x2AED30 };
	WEAK symbol<void(const char* name)> Com_BeginParseSession{ 0x76A490 };
	WEAK symbol<void()> Com_EndParseSession{ 0x76A590 };
	WEAK symbol<const char*(const char** cursor)> Com_Parse{ 0x76A950 };
	WEAK symbol<bool(const char* name, int fileType)> DB_FastfileExists{ 0xA0E50 };
	WEAK symbol<bool(int pack)> Content_IsPackAvailable{ 0x766160 };
	WEAK symbol<std::int64_t(const char* filename, char** buffer)> FS_ReadFile{ 0x7583C0, 0x4C0E60 };
	WEAK symbol<void(void* buffer)> FS_FreeFile{ 0x7583B0, 0x4C0E50 };
	WEAK symbol<void(const char* gameName)> FS_Startup{ 0x757330, 0x4BFDF0 };
	WEAK symbol<void(const char* path, const char* dir)> FS_AddLocalizedGameDirectory{ 0x755850, 0x4BE590 };
	WEAK symbol<void(int localClientNum, const char* map, bool mapIsPreloaded)> SV_StartMap{ 0x6D8200 };
	WEAK symbol<void(const char* reason)> SV_Shutdown{ 0x6DBF50 };
	WEAK symbol<bool()> SV_Loaded{ 0x6DB810, 0x58A2C0 };
	WEAK symbol<void(mp::client_t* client, svscmd_type type, const char* format, ...)> SV_SendServerCommand{ 0x6E0BA0 };
	WEAK symbol<void(int localClientNum, const char* text)> CL_ForwardCommandToServer{ 0x75060 };

	WEAK symbol<const char*(int keynum, int translate, int unk)> Key_KeynumToString{ 0x45F950 };

	WEAK symbol<void(unsigned int localClientNum)> CG_DeployServerCommandString{ 0x431EB0 };

	WEAK symbol<void(XAssetType type, void(*callback)(XAssetHeader, void*), void* data,
		bool includeOverride)> DB_EnumXAssets_FastFile{ 0xA0B00, 0x2AAFF0 };
	WEAK symbol<const char*(const XAsset* asset)> DB_GetXAssetName{ 0x4A3EF0, 0x2764F0 };
	WEAK symbol<const char*(XAssetType type)> DB_GetXAssetTypeName{ 0x4A3F10, 0x276510 };
	WEAK symbol<void(XZoneInfo* zoneInfo, unsigned int zoneCount, DBSyncMode syncMode)> DB_LoadXAssets{ 0xA4F60, 0x2ADB50 };
	WEAK symbol<void(const char* zoneName, int zoneFlags, int isBaseMap)> DB_TryLoadXFileInternal{ 0xACE30, 0x2AF980 };
	WEAK symbol<void(uint16_t* zoneIndices, unsigned int zoneCount, bool createDefault)> DB_UnloadXZones{ 0xADE50, 0x2B05D0 };
	WEAK symbol<XAssetHeader(XAssetType type, const char* name, int allowCreateDefault)> DB_FindXAssetHeader{ 0xA1080, 0x2AB340 };
	WEAK symbol<void()> DB_SyncXAsset{ 0xACA60 };
	WEAK symbol<int(XAssetType type, const char* name)> DB_XAssetExists{ 0xAE400, 0x2B0870 };
	WEAK symbol<int(XAssetType type, const char* name)> DB_IsXAssetDefault{ 0xA3C90, 0x2ACEB0 };
	WEAK symbol<int(const RawFile* rawfile)> DB_GetRawFileLen{ 0xA27C0, 0x2AC1D0 };
	WEAK symbol<void(const RawFile* rawfile, char* buf, int size)> DB_GetRawBuffer{ 0xA2650, 0x2AC060 };

	WEAK symbol<void(const char* mapName, const char* gameType)> CL_PreloadMap{ 0x83950 };
	WEAK symbol<void(const char* mapName)> CL_PreloadMap2{ 0x837E0 };
	WEAK symbol<void(unsigned int localClientNum)> CL_CheckForResend{ 0x6AF20 };
	WEAK symbol<bool(int localClientNum)> CL_IsLocalClientInGame{ 0x7E110 };
	WEAK symbol<void(int localClientNum, bool active)> CL_SetLocalClientActive{ 0x4A2600 };
	// Copy cg->refdef.view.org / axis[0]; the native wrappers handle CG_GetLocalClient's caller check.
	WEAK symbol<void(int localClientNum, float* pos)> CL_GetViewPos{ 0x7B8B0 };
	WEAK symbol<void(int localClientNum, float* forward)> CL_GetViewForward{ 0x7B880 };
	// MP only. Use call_safe: this getter decrypts the client pointer and checks its caller.
	WEAK symbol<const std::byte*(int localClientNum)> CL_GetLocalClientActive{ 0x795D0 };
	WEAK symbol<void(int a, int b)> CL_VirtualLobbyShutdown{ 0x8BB80 };
	WEAK symbol<bool(int localClientNum, netadr_s* from, msg_t* msg, int time)> CL_DispatchConnectionlessPacket{ 0x6F7E0 };
	WEAK symbol<void(int localClientNum, void* sessionInfo, netadr_s* to, const char* mapname, const char* gametype)> CL_ConnectAndPreloadMap{ 0x6CCA0 };
	WEAK symbol<void()> CL_Connect{ 0x6D0A0 };
	WEAK symbol<void()> CL_Disconnect_f{ 0x6F7A0 };
	WEAK symbol<void()> CL_Live_StartPrivateMatchHost{ 0x80290 };
	WEAK symbol<void()> CL_Live_StopHub{ 0x804C0 };
	WEAK symbol<int(int localClientNum)> CL_ControllerIndexFromClientNum{ 0x4A0B80 };
	WEAK symbol<char*(int controllerIndex)> CL_GetUsernameForLocalClient{ 0x789680 };
	WEAK symbol<bool(int controllerIndex, char* name, std::size_t nameSize)> Live_GetLocalClientName{ 0x7896E0 };

	WEAK symbol<void(uint16_t ent, const char* menu)> CG_RegisterHubVendorTarget{ 0x2ED20 };

	// Native getter used by the MP/Zombies Engine.InFrontend Lua binding.
	WEAK symbol<bool()> UI_InFrontend{ 0x3189F0 };
	WEAK symbol<void(int localClientNum, const char** args)> UI_RunMenuScript{ 0x746A50 };
	WEAK symbol<void(int localClientNum)> UI_StartServer{ 0x74A440 };
	WEAK symbol<void()> GameInfo_UpdateArenas{ 0x650A70 };
	WEAK symbol<int(const char* mapName)> GameInfo_GetIndexForMapName{ 0x650490 };
	WEAK symbol<const char*(const char* reference)> UI_SafeTranslateString{ 0x661C60 };
	WEAK symbol<void(const char* sourceString, ConversionArguments* arguments, char* outputString,
		int outputStringSize)> UI_ReplaceConversions{ 0x661AA0 };
	WEAK symbol<const char*(const char* mapName)> UI_GetMapDisplayName{ 0x6505A0 };
	WEAK symbol<const char*(const char* gameType)> UI_GetCustomizedGameTypeDefaultDisplayName{ 0x650160 };
	WEAK symbol<int(const char* mapName)> UI_GetListIndexFromMapName{ 0x650510 };
	WEAK symbol<void(const char* mapname, const char* gametype)> UI_SetMap{ 0x74A050 };
	WEAK symbol<void(int localClientNum)> UI_Map{ 0x744C30 };

	WEAK symbol<uint16_t(char* dst, const char* src, int length)> Sys_ChecksumCopy{ 0x75FB80 };
	WEAK symbol<int(netsrc_t sock, int length, const void* data, const netadr_s* to)> Sys_SendPacket{ 0x7B0F50 };
	WEAK symbol<int(netsrc_t sock, int length, const void* data, const netadr_s* to)> NET_SendPacket{ 0x66E290 };
	WEAK symbol<int(const netadr_s* a, const netadr_s* b)> NET_CompareAdr{ 0x66DAE0 };
	WEAK symbol<int(const netadr_s* a, const netadr_s* b)> NET_CompareBaseAdr{ 0x66DB50 };
	WEAK symbol<int(const char* address, netadr_s* out)> NET_StringToAdr{ 0x66E3E0 };
	WEAK symbol<void(const netadr_s* address, sockaddr* s)> NetadrToSockadr{ 0x75F9E0 };
	WEAK symbol<void(const netadr_s* from, msg_t* msg)> SV_ConnectionlessPacket{ 0x6DEE70 };
	WEAK symbol<void(const netadr_s* from, const msg_t* msg)> NET_QueueClientPacket{ 0x66DC40 };

	WEAK symbol<PartyData*(int unk)> Lobby_GetPartyData{ 0x47D050 };
	WEAK symbol<void*(int localClientNum)> Lobby_GetLocalClientData{ 0x470D30 };
	WEAK symbol<unsigned int(void* localClientData)> Lobby_GetGameSettingsIndex{ 0x470D50 };
	WEAK symbol<PartyData*(void* localClientData)> Lobby_GetPartyDataFromLocalClient{ 0x470F20 };
	WEAK symbol<const SessionData*(PartyData* partyData)> Lobby_GetSessionData{ 0x470F50 };
	WEAK symbol<PartyData*()> Party_GetPrivatePartyData{ 0x47E350 };
	WEAK symbol<PartyData*()> Live_GetGameParty{ 0x789620 };
	WEAK symbol<std::uint8_t(PartyData* partyData, std::uint64_t xuid)> Party_FindMemberByXUID{ 0x6FDDA0 };
	WEAK symbol<int(PartyData* partyData)> Party_IsRunning{ 0x47A6C0 };
	WEAK symbol<void(PartyData* partyData)> Party_Sleep{ 0x484250 };
	WEAK symbol<int(PartyData* partyData)> Party_AreWeHost{ 0x47A6F0 };
	WEAK symbol<bool(PartyData* partyData, int memberIndex)> Party_IsHost{ 0x480F10 };
	WEAK symbol<int(PartyData* partyData, int memberIndex)> Party_IsMemberLocalPlayer{ 0x481320 };
	WEAK symbol<int(PartyData* partyData, int memberIndex)> Party_IsMemberUIVisible{ 0x481370 };
	WEAK symbol<int(PartyData* partyData)> Party_IsWaitingForMembers{ 0x4819A0 };
	WEAK symbol<int(PartyData* partyData)> Party_GetPublicMatch{ 0x197190 };
	WEAK symbol<void(PartyData* partyData, int maxClients)> Party_SetMaxClients{ 0x1973D0 };
	WEAK symbol<void(PartyData* partyData, int minClients)> Party_SetMinClients{ 0x1973E0 };
	WEAK symbol<int(PartySettings* settings)> PartySettings_GetPrivateMatch{ 0x197140 };
	WEAK symbol<int(PartySettings* settings)> PartySettings_GetRankedMatch{ 0x197180 };
	WEAK symbol<void(PartySettings* settings, bool privateMatch)> PartySettings_SetPrivateMatch{ 0x1973F0 };
	WEAK symbol<void(PartySettings* settings, bool publicMatch)> PartySettings_SetPublicMatch{ 0x197440 };
	WEAK symbol<void(PartySettings* settings, bool rankedMatch)> PartySettings_SetRankedMatch{ 0x197430 };
	WEAK symbol<int()> Lobby_HowManyPlayersCanWeHost{ 0x663BF0 };
	WEAK symbol<void()> PartyHost_NotifyPrivateMatchCreated{ 0x12A2F0 };
	WEAK symbol<std::int64_t(PartyData* partyData, std::uint8_t state)> PartyHost_SetState{ 0x494930 };
	WEAK symbol<void(PartyData* partyData, unsigned int localControllerIndex)> PartyHost_PreMatch{ 0x48D8C0 };
	WEAK symbol<void(PartyData* partyData, void* activeClient)> PartyHost_StartMatch{ 0x4917B0 };
	WEAK symbol<std::int64_t(PartyData* partyData, void* activeClient)> PartyHost_AutoStart{ 0x491A80 };
	WEAK symbol<void(PartyData* partyData, std::uint8_t memberIndex, unsigned int notify, const char* reason)> PartyHost_KickMember{ 0x48CE90 };
	WEAK symbol<std::int64_t(PartyData* partyData, void* commandData, netadr_s* from, msg_t* msg)> PartyClient_HandleGo{ 0x4728F0 };
	WEAK symbol<void(PartyData* partyData, std::uint32_t* activeClient, netadr_s* from)> PartyClient_ProcessPartyState{ 0x4777E0 };
	WEAK symbol<std::int64_t(int controllerIndex)> PartyClient_SetLocalReadyUpFlag{ 0x483CE0 };
	WEAK symbol<const char*()> PartyHost_EndMatch{ 0x6DFEB0 };
	WEAK symbol<const char*(PartyData* partyData)> Party_GetMapName{ 0x1970E0 };
	WEAK symbol<const char*(PartyData* partyData)> Party_GetGameType{ 0x1970A0 };
	WEAK symbol<void(PartyData* partyData, const char* gametype)> Party_SetGameType{ 0x1973A0 };
	WEAK symbol<void(PartyData* partyData, const char* mapname)> Party_SetMapName{ 0x1973C0 };
	WEAK symbol<SessionData*(int sessionIndex)> Session_GetData{ 0x6FDE10 };
	WEAK symbol<int(const SessionData* session)> Session_AreInvitesBlocked{ 0x827570 };
	WEAK symbol<void(const void* address, char* buffer)> Session_HostAddressToString{ 0x66EDD0 };
	WEAK symbol<void(const void* key, char* buffer)> Session_KeyToString{ 0x66D970 };
	WEAK symbol<void(std::uint64_t sessionId, char* buffer)> Session_IdToString{ 0x66D9B0 };

	WEAK symbol<bool()> BG_BotFastFileEnabled{ 0x3879A0 };
	WEAK symbol<bool()> BG_BotSystemEnabled{ 0x388180 };
	WEAK symbol<bool(void* unk)> BG_AgentSystemEnabled{ 0x387BC0 };
	WEAK symbol<bool()> BG_BotsUsingTeamDifficulty{ 0x388310 };
	WEAK symbol<uint64_t()> BG_NetDataChecksum{ 0x38BD70 };

	WEAK symbol<unsigned int()> Scr_AllocArray{ 0x68BC40, 0x492480 };
	WEAK symbol<const float*(const float* v)> Scr_AllocVector{ 0x68BDB0, 0x492590 };
	WEAK symbol<const char*(unsigned int index)> Scr_GetString{ 0x690C00, 0x497470 };
	WEAK symbol<void(const char* value)> Scr_AddString{ 0x68FC30, 0x496360 };
	WEAK symbol<void(const float* value)> Scr_AddVector{ 0x68FDE0 };
	WEAK symbol<void(const float* start, const float* end, const Trace* trace)> Scr_AddTrace{ 0x59EA00 };
	WEAK symbol<void()> Scr_MakeArray{ 0x6913B0 };
	WEAK symbol<void()> Scr_AddArray{ 0x68F830 };
	WEAK symbol<void(unsigned int stringValue)> Scr_AddArrayStringIndexed{ 0x68F880 };
	WEAK symbol<void(void* ent)> Scr_AddEntity{ 0x5B8290 };
	WEAK symbol<void(int value)> Scr_AddInt{ 0x68FB50, 0x496280 };
	WEAK symbol<scr_string_t(unsigned int index)> Scr_GetConstString{ 0x690640, 0x496E40 };
	WEAK symbol<int(unsigned int index)> Scr_GetInt{ 0x690970, 0x4971E0 };
	WEAK symbol<float(unsigned int index)> Scr_GetFloat{ 0x690880, 0x497080 };
	WEAK symbol<void(unsigned int index, float* vectorValue)> Scr_GetVector{ 0x690DE0, 0x497650 };
	WEAK symbol<unsigned int()> Scr_GetNumParam{ 0x6909E0, 0x497250 };
	WEAK symbol<void()> Scr_ClearOutParams{ 0x690090, 0x4967C0 };
	WEAK symbol<scr_entref_t(unsigned int entId)> Scr_GetEntityIdRef{ 0x68E560, 0x494CA0 };
	WEAK symbol<int(unsigned int classnum, int entnum, int offset)> Scr_SetObjectField{ 0x5BA910, 0x3C9990 };
	WEAK symbol<void(void* ent, unsigned int stringValue, unsigned int paramcount)> Scr_Notify{ 0x5B9D90, 0x3C9770 };
	WEAK symbol<void(unsigned int id, unsigned int stringValue, unsigned int paramcount)> Scr_NotifyId{ 0x691490, 0x497D40 };
	WEAK symbol<bool(VariableValue* value)> Scr_CastString{ 0x68C050, 0x492830 };
	WEAK symbol<int(unsigned int index)> Scr_GetType{ 0x690D10, 0x497580 };
	WEAK symbol<const char*(unsigned int index)> Scr_GetTypeName{ 0x690D50, 0x4975C0 };
	WEAK symbol<int(unsigned int index)> Scr_GetPointerType{ 0x690B90, 0x497400 };
	WEAK symbol<unsigned int(unsigned int index)> Scr_GetObject{ 0x6909F0, 0x497260 };
	WEAK symbol<const char*(unsigned int index)> Scr_GetConstIString{ 0x690900, 0x497170 };
	WEAK symbol<void(int parmIndex, const char* token, int tokenLen)> Scr_ValidateLocalizedStringRef{ 0x5A04E0, 0x3B3CB0 };
	WEAK symbol<uint16_t(int handle, unsigned int paramcount)> Scr_ExecThread{ 0x6901F0, 0x496930 };
	WEAK symbol<void(scr_string_t filename, unsigned int threadName, char* codePos)> Scr_EmitFunction{ 0x684DC0, 0x48B5E0 };
	WEAK symbol<unsigned int(const char* name)> Scr_LoadScript{ 0x685B10, 0x48C310 };
	WEAK symbol<unsigned int(const char* filename, unsigned int name)> Scr_GetFunctionHandle{ 0x6859A0, 0x48C1A0 };
	WEAK symbol<unsigned int(const char** pName, int* type)> Scr_GetFunction{ 0x684F70, 0x48B790 };
	WEAK symbol<void()> Scr_ErrorInternal{ 0x690150, 0x496890 };
	WEAK symbol<void()> Scr_LoadLevel{ 0x5AF770, 0x3B2250 };
	WEAK symbol<void(unsigned int threadName, const char* codePos)> Scr_SetThreadPosition{ 0x685380, 0x48BBD0 };
	WEAK symbol<void(const char* fmt, ...)> Scr_Error{ 0x6900F0, 0x496830 };
	WEAK symbol<void(const char* fmt, ...)> Scr_ObjectError{ 0x6915F0, 0x497EA0 };
	WEAK symbol<void(int paramIndex, const char* fmt, ...)> Scr_Error2{ 0x691660, 0x497F10 };

	WEAK symbol<void()> GScr_LoadConsts{ 0x5CE110, 0x3E7E50 };
	WEAK symbol<unsigned int(unsigned int parentId, unsigned int name)> FindVariable{ 0x68A950, 0x4910C0 };
	WEAK symbol<unsigned int(int entnum, unsigned int classnum)> FindEntityId{ 0x68A870, 0x490FE0 };
	WEAK symbol<scr_string_t(unsigned int parentId, unsigned int id)> GetVariableName{ 0x68B270, 0x4919E0 };
	WEAK symbol<void(VariableValue* result, unsigned int classnum, int entnum, int offset)> GetEntityFieldValue{ 0x68F150, 0x495870 };
	WEAK symbol<unsigned int(unsigned int)> GetObjectType{ 0x68B080, 0x4917F0 };
	WEAK symbol<unsigned int(unsigned int, unsigned int)> GetVariable{ 0x68B180, 0x4918F0 };
	WEAK symbol<void(unsigned int id)> RemoveRefToObject{ 0x68B3C0, 0x491B30 };
	WEAK symbol<void(int type, VariableUnion value)> RemoveRefToValue{ 0x68B4A0 };
	WEAK symbol<void(uint64_t markPos)> LargeLocalResetToMark{ 0x287590, 0xEBD70 };
	WEAK symbol<void(const char* filename)> ProcessScript{ 0x68F1B0, 0x4958D0 };

	WEAK symbol<unsigned int(unsigned int localId, const char* pos, unsigned int paramcount)> VM_Execute{ 0x6922A0, 0x498B50 };
	
	WEAK symbol<const char*(scr_string_t stringValue)> SL_ConvertToString{ 0x688C90, 0x48F3D0 };
	WEAK symbol<unsigned int(const char* str, unsigned int user)> SL_GetString{ 0x6891F0 };
	WEAK symbol<unsigned int(char const* str)> SL_GetCanonicalString{ 0x685510, 0x48BD60 };

	WEAK symbol<void(errorParm_t code, const char* message, ...)> Com_Error{ 0x90750, 0x46F7C0 };
	WEAK symbol<void(const char* fmt, ...)> Sys_Error{ 0x78AC90, 0x4E9E20 };
	WEAK symbol<void(const char* fmt, ...)> BG_AnimParseError{ 0x375000 };

	WEAK symbol<void*(std::size_t size, std::size_t alignment, int selector)> PMem_AllocFromSource_NoDebug{ 0x769910, 0x4D38D0 };
	WEAK symbol<uint8_t*(uint32_t*)> PMem_GetScriptMemory{ 0x4D6740, 0x2A86F0 };

	WEAK symbol<void(int clearScripts)> G_ShutdownGame{ 0x562920, 0x3768C0 };

	WEAK symbol<const char*()> CM_EntityString{ 0x63DC30, 0x459290 };
	WEAK symbol<unsigned short(const Trace* trace)> Trace_GetEntityHitId{ 0x647A50 };
	
	WEAK symbol<void*> g_scr_func_table{ 0xAC9BE40, 0x9D1E000 };
	WEAK symbol<void*> g_scr_meth_table{ 0xAC9DC70, 0x9D1FE30 };

	WEAK symbol<CmdArgs> sv_cmd_args{ 0xAA763C0, 0x97D7CB0 };
	WEAK symbol<CmdArgs> cmd_args{ 0xAA762D0, 0x97D7BC0 };
	WEAK symbol<cmd_function_s*> sv_cmd_functions{ 0xAA763B8, 0x97D7DA8 };
	WEAK symbol<cmd_function_s*> cmd_functions{ 0xAA762C8, 0x97D7CA8 };
	WEAK symbol<CmdText> cmd_textArray{ 0xAA764A8, 0x97D7D98 };
	WEAK symbol<const char*> command_whitelist{ 0xF91FC0, 0xAD7650 };
	WEAK symbol<unsigned int> cmd_funcCount{ 0xAA764C8, 0x97D7EB0 };
	WEAK symbol<void*> cmd_funcArray{ 0xAA764D0, 0x97D7DB0 };

	WEAK symbol<int> dvarCount{ 0x14DB5DC, 0xAEF3008 };
	WEAK symbol<dvar_t> dvarPool{ 0x2701C70, 0xAEF3010 };

	WEAK symbol<int> keyCatchers{ 0x1BAF4E0, 0x3425600 };
	WEAK symbol<PlayerKeyState> playerKeys{ 0x8B90F4C, 0x3421FCC };

	WEAK symbol<int> sv_map_restart{ 0xBB4FE60, 0xB39AD14 };
	WEAK symbol<int> sv_loadScripts{ 0xBB4FE64, 0xB39AD18 };

	WEAK symbol<char> g_zones{ 0x58360E0, 0x6907D50 };

	WEAK symbol<GfxDrawMethod> gfxDrawMethod{ 0xFE083E8 };

	WEAK symbol<MapEnts*> cm_mapEnts{ 0xAA74170, 0x97D3BF0 };
	
	WEAK symbol<int> sv_maxclients{ 0xC5FBA50 };
	WEAK symbol<int> sv_migrate{ 0xBB4FE68 };
	WEAK symbol<int> g_skipReadAlwaysLoadedAssets{ 0x11112E4 };
	WEAK symbol<int> frontend_state{ 0xE236DA0 };
	WEAK symbol<char> databaseCompletedEvent2{ 0x27CEC67 };

	WEAK symbol<char> virtualLobby_Loaded{ 0x1BD36F8 };
	WEAK symbol<char> virtualLobby_Requested{ 0x1BD36F9 }; // SV_Startup's frontend allocation gate

	WEAK symbol<SOCKET> ip_socket{ 0xD8B0540 };

	WEAK symbol<scrVarGlob_t> scr_VarGlob{ 0xB2FBF80, 0xA37E180 };
	WEAK symbol<scrVmPub_t> scr_VmPub{ 0xBB0E1C0, 0xAB903C0 };
	WEAK symbol<function_stack_t> scr_function_stack{ 0xBB18F60, 0xAB9B160 };
	
	constexpr auto CMD_MAX_NESTING = 8;

	namespace sp
	{
		WEAK symbol<void(int savegame, int loadScripts)> SV_MapRestart{ 0x0, 0x5883E0 };
		WEAK symbol<sp::playerState_s*(int clientNum)> SV_GetPlayerstateForClientNum{ 0x0, 0x589830 };

		WEAK symbol<Weapon(const char* name)> G_GetWeaponForName{ 0x0, 0x3D4A30 };
		WEAK symbol<bool(sp::playerState_s* ps, const Weapon* weapon, int dualWield, int startAlt,
			int a5, int a6)> G_GivePlayerWeapon{ 0x0, 0x3D5010 };
		WEAK symbol<void(sp::playerState_s* ps, const Weapon* weapon, int hadWeapon)> G_InitializeAmmo{ 0x0, 0x36EE60 };
		WEAK symbol<void(char clientNum, const Weapon* weapon)> G_SelectWeapon{ 0x0, 0x3D59D0 };
		WEAK symbol<int(sp::playerState_s* ps, const Weapon* weapon)> G_TakePlayerWeapon{ 0x0, 0x3D5DD0 };
		WEAK symbol<bool(sp::gentity_s* target, const sp::gentity_s* inflictor, sp::gentity_s* attacker,
			const float* direction, const float* point, int damage, int damageFlags, int meansOfDeath,
			const Weapon* weapon, bool isAlternate, int timeOffset, int hitLocation,
			unsigned int modelIndex, scr_string_t partName)> G_Damage{ 0x0, 0x3669B0 };

		WEAK symbol<void(int localClientNum, const char* message, int type)> CG_GameMessage{ 0x0, 0x20DDF0 };
		// SP CG_CalcViewValues (0x242430): refdef.view.org and the first view-axis row.
		WEAK symbol<const float> refdef_view_origin{ 0x0, 0x2D59224 };
		WEAK symbol<const float> refdef_view_forward{ 0x0, 0x2D59230 };
		WEAK symbol<sp::gentity_s> g_entities{ 0x0, 0x8313160 };
	}

	namespace mp
	{
		WEAK symbol<void(mp::client_t* client, const char* reason, std::uint8_t notify)> SV_DropClient{ 0xF4030 };
		WEAK symbol<const char*(char clientNum, int scriptPersId)> ClientConnect{ 0x546E20 };
		WEAK symbol<void(unsigned int index, char* buffer, int size)> SV_GetConfigstring{ 0x6DADE0 };
		WEAK symbol<void(unsigned int index, const char* value)> SV_SetConfigstring{ 0x6DBAC0 };
		WEAK symbol<const char*(const char* info, const char* key)> Info_ValueForKey{ 0x76D2A0 };
		WEAK symbol<unsigned int(unsigned int settingsIndex)> SV_AgentGetMaxAgents{ 0x69E6C0 };
		WEAK symbol<void(int migrate, int loadScripts)> SV_MapRestart{ 0x6D6F60 };
		WEAK symbol<mp::playerState_s*(int clientNum)> SV_GetPlayerstateForClientNum{ 0x6D9AF0 };
		// Human-player calls in the MP setorigin (0x10854B) and setplayerangles (0x1087DD) methods.
		WEAK symbol<void(mp::gentity_s* ent, const float* origin, int toggleTeleportBit)> G_ClientMP_SetClientOrigin{ 0x548820 };
		WEAK symbol<void(mp::gentity_s* ent, const float* angles)> G_ClientMP_SetClientViewAngles{ 0x548930 };

		WEAK symbol<mp::gentity_s*(unsigned int index)> Scr_GetEntity{ 0x5B8A10 };
		WEAK symbol<unsigned int(mp::gentity_s* ent, int handle, unsigned int paramcount)> Scr_ExecEntThread{ 0x5B8520 };

		WEAK symbol<void(mp::gentity_s* ent)> G_Missile_DestroyPhysics{ 0x567700 };
		WEAK symbol<void(mp::gentity_s* ent)> G_FreeEntity{ 0x5C07D0 };
		WEAK symbol<Weapon(const char* name)> G_GetWeaponForName{ 0x5C4C00 };
		WEAK symbol<void()> G_SetWeaponConfigstrings{ 0x55C7B0 };
		WEAK symbol<void(unsigned int weaponIndex)> G_RegisterWeapon{ 0x55B380 };
		WEAK symbol<Weapon(const char* name, void(*register_callback)(unsigned int weaponIndex))> BG_GetWeaponIndexForName{ 0x3B6EF0 };
		WEAK symbol<int(unsigned int index)> ConfigStringUsesNetConstStrings{ 0xDFC80 };
		WEAK symbol<void(int localClientNum)> CG_ConfigStringModified{ 0x431740 };
		WEAK symbol<const char*(unsigned int index)> CL_GetConfigString{ 0x79160 };
		WEAK symbol<void(int localClientNum, unsigned int weaponIndex)> CG_SetupWeaponConfigString{ 0x524A0 };
		WEAK symbol<void()> CG_RefreshWeaponHud{ 0x4E510 };
		WEAK symbol<void(int localClientNum, int sequence)> CG_ExecuteNewServerCommands{ 0x4350D0 };
		WEAK symbol<void(int localClientNum)> CG_UpdateViewmodels{ 0x5D0C0 };
		WEAK symbol<void(int localClientNum, mp::cg_t* cg, int hand)> CG_UpdateViewmodelHand{ 0x103970 };
		WEAK symbol<mp::viewModelInfo_t> cg_viewModelInfo{ 0x8B0CBD0 };
		WEAK symbol<int(DObj* obj, unsigned int animIndex, float weight, float goalTime, float rate,
			scr_string_t notifyName, unsigned int notifyType, int restart)> XAnimSetGoalWeight{ 0x7CACF0 };
		WEAK symbol<void()> Com_ArchiveDObjs{ 0x6645F0 };
		WEAK symbol<void(const std::uint16_t** handles, DObj** objects)> Com_GetClientDObjBuffers{ 0x663E30 };
		WEAK symbol<const DObjMaterialPool> material_slots{ 0xD9C8950 };
		WEAK symbol<const unsigned int> client_dobj_count{ 0xAC4EAC0 };
		WEAK symbol<void(DObj* obj)> DObjFreeMaterialParams{ 0x7C2000 };
		WEAK symbol<const DObjMaterialParams*(const DObj* obj)> DObjGetMaterialParams{ 0x7C20F0 };
		WEAK symbol<void(DObj* obj, float value, float duration)> DObjSetMaterialScriptParam{ 0x7C0160 };
		WEAK symbol<void*(const DObj* obj)> DObjGetTree{ 0x7B8620 };
		WEAK symbol<float(const void* tree, unsigned int animIndex)> XAnimGetRate{ 0x7C8FA0 };
		WEAK symbol<float(const void* tree, unsigned int animIndex)> XAnimGetTime{ 0x7C9480 };
		WEAK symbol<void(void* tree, unsigned int animIndex, float time)> XAnimSetTime{ 0x7CB280 };
		WEAK symbol<const Weapon*(const mp::playerState_s* ps)> BG_GetViewmodelWeapon{ 0x3B60F0 };
		WEAK symbol<bool(const mp::playerState_s* ps)> BG_IsSprintAccelerated{ 0x153E90 };
		WEAK symbol<int(const Weapon* weapon, bool isAlternate)> BG_GetWeaponType{ 0x3BDCE0 };
		WEAK symbol<unsigned int(const mp::playerState_s* ps, const Weapon* weapon, bool isAlternate,
			int hand, int empty, bool a6)> BG_GetReloadAnim{ 0x3C0DD0 };
		WEAK symbol<bool(const mp::playerState_s* ps, unsigned int anim, int hand, bool a4)> BG_HasWeaponAnim{ 0x3C3E80 };
		WEAK symbol<const XAnimParts*(const mp::playerState_s* ps, int hand, bool isAlternate,
			unsigned int anim, bool a5)> BG_GetWeaponAnim{ 0x3C4FB0 };
		WEAK symbol<unsigned int()> BG_GetNumWeapons{ 0x3B5F90 };
		WEAK symbol<const XAssetHeader> bg_weaponCompleteDefs{ 0x8A9C660 };
		WEAK symbol<int(mp::playerState_s* ps, const Weapon* weapon, int dualWield, int startAlt,
			int a5, unsigned char sourceClientNum, unsigned short a7, unsigned short a8)> G_GivePlayerWeapon{ 0x5C5290 };
		WEAK symbol<void(mp::playerState_s* ps, const Weapon* weapon, int hadWeapon)> G_InitializeAmmo{ 0x55AD90 };
		WEAK symbol<void(char clientNum, const Weapon* weapon)> G_SelectWeapon{ 0x5C6120 };
		WEAK symbol<int(mp::playerState_s* ps, const Weapon* weapon)> G_TakePlayerWeapon{ 0x5C6490 };
		WEAK symbol<void(scr_entref_t entref)> PlayerCmd_Suicide{ 0x549F40 };

		WEAK symbol<mp::gentity_s*(const char* name, int customizationGroup)> SV_AddBot{ 0xF2650 };

		WEAK symbol<bool()> Sys_IsMainThread{ 0x674D60 };
		WEAK symbol<HANDLE(int folder, const char* filename)> Sys_CreateFile{ 0x770450 };

		WEAK symbol<XAssetEntry*(XAssetType type, const char* name)> DB_FindXAssetEntry{ 0xA0FC0 };
		WEAK symbol<unsigned int> db_hashTable{ 0x27D1110 };
		WEAK symbol<XAssetEntry> g_assetEntryPool{ 0x50F60E0 };
		WEAK symbol<void*> g_assetPool{ 0xB2F780 };
		WEAK symbol<int> g_poolSize{ 0xD90990 };
		WEAK symbol<int> g_zoneCount{ 0x290B124 };
		WEAK symbol<unsigned short> g_zoneHandles{ 0x59ADC90 };
		WEAK symbol<volatile long> db_assetReadCount{ 0x1BA03C8 };
		WEAK symbol<volatile long> db_assetWriteCount{ 0x1BA03CC };

		WEAK symbol<unsigned int> bg_lastParsedWeaponIndex{ 0x8A9C640 };

		WEAK symbol<int> ui_arenas_dirty{ 0xAB0F8AC };

		WEAK symbol<int(mp::gentity_s* entity)> SV_SpawnTestClient{ 0xF6AA0 };
		WEAK symbol<bool(char clientNum)> SV_HasAssignedTeam_Internal{ 0x6DF9D0 };
		WEAK symbol<void(char clientNum, int team)> SV_SetAssignedTeam{ 0x6E1410 };

		// SV_SpawnServer and SV_MapRestart update this ID before publishing configstring 3.
		WEAK symbol<unsigned int> sv_serverId{ 0xBC50AB8 };
		WEAK symbol<int> svs_time{ 0xC5FBA44 };
		WEAK symbol<mp::client_t*> svs_clients{ 0xC5FBA58 };
		WEAK symbol<mp::gentity_s> g_entities{ 0x9ED4430 };
		WEAK symbol<int> level_time{ 0xA0E571C };
		WEAK symbol<int> level_previousTime{ 0xA0E5720 };
		WEAK symbol<const char*> scr_programBuffer{ 0xB12A070 };
		WEAK symbol<scr_string_t> scr_const_death{ 0xA6002EC };
		// Level object ID used by Scr_NotifyLevel (0x691560).
		WEAK symbol<unsigned int> levelEntityId{ 0xB12A030 };

		WEAK symbol<clipMap_t> cm{ 0xAA73E80 };
		WEAK symbol<GfxWorld*> gfx_world{ 0xFE1B8F0 };
		WEAK symbol<ComWorld> com_world{ 0xAAA3760 };
		WEAK symbol<int> scene_spot_light_limit{ 0x1357E20 };
		WEAK symbol<int> scene_omni_light_limit{ 0x1357E24 };
		WEAK symbol<int> scene_model_count{ 0x1484384 };
		WEAK symbol<GfxSceneModel> scene_models{ 0x1484390 };
	}

	WEAK symbol<void(bool frontend, bool cg)> LUI_CoD_Init{ 0x318A00, 0x19CA30 };
	WEAK symbol<void()> LUI_CoD_Shutdown{ 0x31B6F0, 0x19EF50 };
	WEAK symbol<void(bool cg)> LUI_CoD_Restart{ 0x3200A0, 0x1A3810 };
	WEAK symbol<void()> LUI_EnterCriticalSection{ 0xBE8D0, 0x18B1F0 };
	WEAK symbol<void()> LUI_LeaveCriticalSection{ 0xC5F80, 0x191FB0 };
	WEAK symbol<std::int64_t(void* transactionId)> AE_GenerateTransactionId{ 0x8390A0 };
	WEAK symbol<bool(unsigned int controllerIndex, const void* transactionId)> AE_FetchUserAchievements{ 0x139350 };
	WEAK symbol<int(const char* name)> AE_ChallengeNameToId{ 0x139D50 };
	WEAK symbol<bool(int controllerIndex, const int* ids, unsigned int count)> AE_FetchAchievementsById{ 0x13E220 };
	WEAK symbol<unsigned int(const char* reference)> BG_GetItemGUIDFromReference{ 0x6524C0 };
	WEAK symbol<int(unsigned int controllerIndex, unsigned int itemGuid)> Inventory_GetItemQuantity{ 0x279480 };
	WEAK symbol<bool(unsigned int itemGuid)> Inventory_IsItemGuidAZMConsumable{ 0x652490 };

	namespace hks
	{
		WEAK symbol<lua_State*> lui_lua_state{ 0x1BD3D08, 0x2A39810 };
		WEAK symbol<lua_State*> clientscript_lua_state{ 0x6CA66B8, 0x1154638 };

		WEAK symbol<void(lua_State* s, const char* str, int l)> hksi_lua_pushlstring{ 0x104620, 0x2B830 };
		WEAK symbol<HksObject*(HksObject* result, lua_State* s, const HksObject* table, const HksObject* key)> hks_obj_getfield{ 0x2D8580, 0x192211 };
		WEAK symbol<void(lua_State* s, const HksObject* tbl, const HksObject* key, const HksObject* val)> hks_obj_settable{ 0x2D96B0, 0x14DA70 };
		WEAK symbol<HksObject*(HksObject* result, lua_State* s, const HksObject* table, const HksObject* key)> hks_obj_gettable{ 0x2D8AA0, 0x14CE60 };
		WEAK symbol<void(lua_State* s, int nargs, int nresults, const unsigned int* pc)> vm_call_internal{ 0x308800, 0x17CDF0 };
		WEAK symbol<int(lua_State* s, int nargs, int nresults, int errfunc)> hksi_lua_pcall{ 0x2DD2E0, 0x1517D0 };
		WEAK symbol<void(lua_State* s)> hksi_lua_error{ 0x2DBFF0, 0x1504E0 };
		WEAK symbol<void(CallStack* stack, lua_State* s, int size, bool exact)> grow_api_stack{ 0x2D6CD0, 0x14B090 };
		WEAK symbol<HashTable*(lua_State* s, unsigned int arraySize, unsigned int hashSize)> Hashtable_Create{ 0x2C8490, 0x13C850 };
		WEAK symbol<int(lua_State* s, int t)> hksi_luaL_ref{ 0x2DB960, 0x14FE50 };
		WEAK symbol<void(lua_State* s, int t, int ref)> hksi_luaL_unref{ 0x2DBC10, 0x150100 };
		WEAK symbol<int(lua_State* s, const HksCompilerSettings* options, const char* buff, unsigned int sz, const char* name)> hksi_hksL_loadbuffer{ 0x2DA020, 0x14E510 };
		WEAK symbol<int(lua_State* state, void* compiler_options, void* reader, void* reader_data, const char* chunk_name)> load{ 0x2D7D10, 0x14C0D0 };
		WEAK symbol<int(lua_State* s, const char* what, lua_Debug* ar)> hksi_lua_getinfo{ 0x2DC230, 0x150720 };
		WEAK symbol<int(lua_State* s, int level, lua_Debug* ar)> hksi_lua_getstack{ 0x2DCB60, 0x151050 };
		WEAK symbol<void(lua_State* s, const char* fmt, ...)> hksi_luaL_error{ 0x2DB890, 0x14FD80 };
		WEAK symbol<const char*> s_compilerTypeName{ 0xF7B340, 0xAC1830 };

		WEAK symbol<int(lua_State* s)> package_require{ 0x2C3080, 0x137440 };
		WEAK symbol<int(lua_State* s)> base_print{ 0x2BA3F0, 0x12E7B0 };

		// cclosure_Create is inlined, we'll use this to reimplement cclosure_Create
		WEAK symbol<void(lua_State* s, lua_function function, int num_upvalues, 
			const char* name, int internal_, int profilerTreatClosureAsFunc)> hksi_lua_pushcclosure{ 0x2DAB70, 0x14F060 };
	}
}
