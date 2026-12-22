#pragma once

#define PROTOCOL 1

#ifdef __cplusplus
#include "types/collision.hpp"
#include "types/materials.hpp"
#include "types/rendering.hpp"

namespace game
{
#endif
	typedef float vec_t;
	typedef vec_t vec2_t[2];
	typedef vec_t vec3_t[3];
	typedef vec_t vec4_t[4];

	struct Glyph
	{
		uint16_t letter;
		char x0;
		char y0;
		unsigned char dx;
		unsigned char pixelWidth;
		unsigned char pixelHeight;
		float s0;
		float t0;
		float s1;
		float t1;
	};

	// Taken from S1, probably not correct for all cases but good enough for now
	struct Font_s
	{
		const char* fontName;
		int pixelHeight; 
		int glyphCount;
		Material* material;
		Material* glowMaterial;
		Glyph* glyphs;
	};

	struct ConversionArguments
	{
		int argCount;
		const char* args[9];
	};
	static_assert(offsetof(ConversionArguments, args) == 0x8);
	static_assert(sizeof(ConversionArguments) == 0x50);

	struct CmdText
	{
		char* data;
		int maxsize;
		int cmdsize;
	};

	// Not really correct in all cases but good enough for now
	enum keyNum_t
	{
		K_NONE = 0x0,
		K_FIRSTGAMEPADBUTTON_RANGE_1 = 0x1,
		K_BUTTON_A = 0x1,
		K_BUTTON_B = 0x2,
		K_BUTTON_X = 0x3,
		K_BUTTON_Y = 0x4,
		K_BUTTON_LSHLDR = 0x5,
		K_BUTTON_RSHLDR = 0x6,
		K_LASTGAMEPADBUTTON_RANGE_1 = 0x6,
		K_BS = 0x8,
		K_TAB = 0x9,
		K_ENTER = 0xD,
		K_FIRSTGAMEPADBUTTON_RANGE_2 = 0xE,
		K_BUTTON_START = 0xE,
		K_BUTTON_BACK = 0xF,
		K_BUTTON_LSTICK = 0x10,
		K_BUTTON_RSTICK = 0x11,
		K_BUTTON_LTRIG = 0x12,
		K_BUTTON_RTRIG = 0x13,
		K_DPAD_UP = 0x14,
		K_FIRSTDPAD = 0x14,
		K_DPAD_DOWN = 0x15,
		K_DPAD_LEFT = 0x16,
		K_DPAD_RIGHT = 0x17,
		K_BUTTON_LSTICK_ALTIMAGE2 = 0x10,
		K_BUTTON_RSTICK_ALTIMAGE2 = 0x11,
		K_BUTTON_LSTICK_ALTIMAGE = 0xBC,
		K_BUTTON_RSTICK_ALTIMAGE = 0xBD,
		K_LASTDPAD = 0x17,
		K_LASTGAMEPADBUTTON_RANGE_2 = 0x17,
		K_ESCAPE = 0x1B,
		K_FIRSTGAMEPADBUTTON_RANGE_3 = 0x1C,
		K_APAD_UP = 0x1C,
		K_FIRSTAPAD = 0x1C,
		K_APAD_DOWN = 0x1D,
		K_APAD_LEFT = 0x1E,
		K_APAD_RIGHT = 0x1F,
		K_LASTAPAD = 0x1F,
		K_LASTGAMEPADBUTTON_RANGE_3 = 0x1F,
		K_SPACE = 0x20,
		K_GRAVE = 0x60,
		K_TILDE = 0x7E,
		K_BACKSPACE = 0x7F,
		K_ASCII_FIRST = 0x80,
		K_ASCII_181 = 0x80,
		K_ASCII_191 = 0x81,
		K_ASCII_223 = 0x82,
		K_ASCII_224 = 0x83,
		K_ASCII_225 = 0x84,
		K_ASCII_228 = 0x85,
		K_ASCII_229 = 0x86,
		K_ASCII_230 = 0x87,
		K_ASCII_231 = 0x88,
		K_ASCII_232 = 0x89,
		K_ASCII_233 = 0x8A,
		K_ASCII_236 = 0x8B,
		K_ASCII_241 = 0x8C,
		K_ASCII_242 = 0x8D,
		K_ASCII_243 = 0x8E,
		K_ASCII_246 = 0x8F,
		K_ASCII_248 = 0x90,
		K_ASCII_249 = 0x91,
		K_ASCII_250 = 0x92,
		K_ASCII_252 = 0x93,
		K_END_ASCII_CHARS = 0x94,
		K_COMMAND = 0x96,
		K_CAPSLOCK = 0x97,
		K_POWER = 0x98,
		K_PAUSE = 0x99,
		K_UPARROW = 0x9A,
		K_DOWNARROW = 0x9B,
		K_LEFTARROW = 0x9C,
		K_RIGHTARROW = 0x9D,
		K_ALT = 0x9E,
		K_CTRL = 0x9F,
		K_SHIFT = 0xA0,
		K_INS = 0xA1,
		K_DEL = 0xA2,
		K_PGDN = 0xA3,
		K_PGUP = 0xA4,
		K_HOME = 0xA5,
		K_END = 0xA6,
		K_F1 = 0xA7,
		K_F2 = 0xA8,
		K_F3 = 0xA9,
		K_F4 = 0xAA,
		K_F5 = 0xAB,
		K_F6 = 0xAC,
		K_F7 = 0xAD,
		K_F8 = 0xAE,
		K_F9 = 0xAF,
		K_F10 = 0xB0,
		K_F11 = 0xB1,
		K_F12 = 0xB2,
		K_F13 = 0xB3,
		K_F14 = 0xB4,
		K_F15 = 0xB5,
		K_KP_HOME = 0xB6,
		K_KP_UPARROW = 0xB7,
		K_KP_PGUP = 0xB8,
		K_KP_LEFTARROW = 0xB9,
		K_KP_5 = 0xBA,
		K_KP_RIGHTARROW = 0xBB,
		K_KP_END = 0xBC,
		K_KP_DOWNARROW = 0xBD,
		K_KP_PGDN = 0xBE,
		K_KP_ENTER = 0xBF,
		K_KP_INS = 0xC0,
		K_KP_DEL = 0xC1,
		K_KP_SLASH = 0xC2,
		K_KP_MINUS = 0xC3,
		K_KP_PLUS = 0xC4,
		K_KP_NUMLOCK = 0xC5,
		K_KP_STAR = 0xC6,
		K_KP_EQUALS = 0xC7,
		K_MOUSE1 = 0xC9,
		K_MOUSE2 = 0xCA,
		K_MOUSE3 = 0xCB,
		K_MOUSE4 = 0xCC,
		K_MOUSE5 = 0xCD,
		K_MWHEELDOWN = 0xCE,
		K_MWHEELUP = 0xCF,
		//K_AUX1 = 0xCF,
		K_AUX2 = 0xD0,
		K_AUX3 = 0xD1,
		K_AUX4 = 0xD2,
		K_AUX5 = 0xD3,
		K_AUX6 = 0xD4,
		K_AUX7 = 0xD5,
		K_AUX8 = 0xD6,
		K_AUX9 = 0xD7,
		K_AUX10 = 0xD8,
		K_AUX11 = 0xD9,
		K_AUX12 = 0xDA,
		K_AUX13 = 0xDB,
		K_AUX14 = 0xDC,
		K_AUX15 = 0xDD,
		K_AUX16 = 0xDE,
		K_LAST_KEY = 0xDF
	};

	struct KeyState
	{
		int down;
		int repeats;
		int binding;
		int bindingOverride;
	};

	static_assert(sizeof(KeyState) == 0x10);
	static_assert(offsetof(KeyState, down) == 0);
	static_assert(offsetof(KeyState, repeats) == 4);
	static_assert(offsetof(KeyState, binding) == 8);
	static_assert(offsetof(KeyState, bindingOverride) == 0xC);

	struct PlayerKeyState
	{
		int overstrikeMode;
		int anyKeyDown;
		int bindingOverrideFlags;
		char __pad0[0x40];
		KeyState keys[256];
		char __pad1[0x360];
	};

	static_assert(sizeof(PlayerKeyState) == 0x13AC);

	// CL_KeyEvent and Key_SetBinding agree in both supported binaries.
	static_assert(offsetof(PlayerKeyState, bindingOverrideFlags) == 8);
	static_assert(offsetof(PlayerKeyState, keys) == 0x4C);

	enum DvarSetSource : std::uint32_t
	{
		DVAR_SOURCE_INTERNAL = 0x0,
		DVAR_SOURCE_EXTERNAL = 0x1,
		DVAR_SOURCE_SCRIPT = 0x2,
		DVAR_SOURCE_UISCRIPT = 0x3,
		DVAR_SOURCE_SERVERCMD = 0x4,
		DVAR_SOURCE_NUM = 0x5,
	};

	enum DvarFlags : std::uint32_t
	{
		DVAR_FLAG_NONE = 0,					// DVAR_NOFLAG
		DVAR_FLAG_SAVED = 0x1,				// DVAR_ARCHIVE
		DVAR_FLAG_LATCHED = 0x2,			// DVAR_LATCH
		DVAR_FLAG_CHEAT = 0x4,				// DVAR_CHEAT
		DVAR_FLAG_REPLICATED = 0x8,			// DVAR_CODINFO
		DVAR_FLAG_NETWORK = 0x10,			// DVAR_SCRIPTINFO
		DVAR_FLAG_TEMP = 0x20,				// DVAR_TEMP
		DVAR_FLAG_TRUE_SAVED = 0x40,		// DVAR_SAVED
		DVAR_FLAG_INTERNAL = 0x80,			// DVAR_INTERNAL
		DVAR_FLAG_EXTERNAL = 0x100,			// DVAR_EXTERNAL
		DVAR_FLAG_USERINFO = 0x200,			// DVAR_USERINFO
		DVAR_FLAG_SERVERINFO = 0x400,		// DVAR_SERVERINFO
		DVAR_FLAG_WRITE = 0x800,			// DVAR_ROM
		DVAR_FLAG_SYSTEMINFO = 0x1000,		// DVAR_SYSTEMINFO
		DVAR_FLAG_READ = 0x2000,			// DVAR_INIT
		DVAR_FLAG_CHANGEABLE_RESET = 0x4000,
		DVAR_FLAG_AUTOEXEC = 0x8000,

		DVAR_UNADDABLE_FLAGS = DVAR_FLAG_LATCHED | DVAR_FLAG_CHEAT | DVAR_FLAG_EXTERNAL | DVAR_FLAG_WRITE | DVAR_FLAG_READ
	};

	enum DvarType : std::uint8_t
	{
		DVAR_TYPE_BOOL = 0x0,
		DVAR_TYPE_FLOAT = 0x1,
		DVAR_TYPE_FLOAT_2 = 0x2,
		DVAR_TYPE_FLOAT_3 = 0x3,
		DVAR_TYPE_FLOAT_4 = 0x4,
		DVAR_TYPE_INT = 0x5,
		DVAR_TYPE_ENUM = 0x6,
		DVAR_TYPE_STRING = 0x7,
		DVAR_TYPE_COLOR = 0x8,
		DVAR_TYPE_FLOAT_3_COLOR = 0x9,
		DVAR_TYPE_BOOL_PROTECTED = 0xA,
		DVAR_TYPE_FLOAT_PROTECTED = 0xB,
		DVAR_TYPE_INT_PROTECTED = 0xC,
		DVAR_TYPE_COUNT = 0xD,
	};

	union DvarValue
	{
		bool enabled;
		int integer;
		unsigned int unsignedInt;
		float value;
		float vector[4];
		const char* string;
		std::uint8_t color[4];
	}; static_assert(sizeof(DvarValue) == 0x10);

	union DvarLimits
	{
		struct
		{
			int stringCount;
			const char* const* strings;
		} enumeration;

		struct
		{
			int min;
			int max;
		} integer;

		struct
		{
			float min;
			float max;
		} value;

		struct
		{
			float min;
			float max;
		} vector;
	}; static_assert(sizeof(DvarLimits) == 0x10);

	struct dvar_t
	{
		const char* name;
		uint32_t flags;
		DvarType type;
		bool modified;
		char __pad[2];

		DvarValue current;
		DvarValue latched;
		DvarValue reset;

		DvarLimits domain;

		bool(__fastcall* domainFunc)(dvar_t*, DvarValue);
		dvar_t* hashNext;
	}; static_assert(sizeof(dvar_t) == 0x60);

	struct GfxDrawMethod
	{
		int drawScene;
		int baseTechType;
		int emissiveTechType;
		int forceTechType;
	}; static_assert(sizeof(GfxDrawMethod) == 0x10);

	struct ScreenPlacement
	{
		vec2_t scaleVirtualToReal;
		vec2_t scaleVirtualToFull;
		vec2_t scaleRealToVirtual;
		vec2_t realViewportPosition;
		vec2_t realViewportSize;
		vec2_t virtualViewableMin;
		vec2_t virtualViewableMax;
		vec2_t realViewableMin;
		vec2_t realViewableMax;
		vec2_t virtualAdjustableMin;
		vec2_t virtualAdjustableMax;
		vec2_t realAdjustableMin;
		vec2_t realAdjustableMax;
		float subScreenLeft;
	};

	enum LocalClientNum_t : std::int32_t
	{
		LOCAL_CLIENT_INVALID = -1,
		LOCAL_CLIENT_0 = 0x0,
		LOCAL_CLIENT_1 = 0x1,
		LOCAL_CLIENT_2 = 0x2,
		LOCAL_CLIENT_3 = 0x3,
		LOCAL_CLIENT_LAST = 0x3,
		LOCAL_CLIENT_COUNT = 0x4,
	};

	struct CmdArgs
	{
		int nesting;
		int localClientNum[8];
		int controllerIndex[8];
		int argc[8];
		const char** argv[8];
		const char* text[8];
	};
	static_assert(offsetof(CmdArgs, argc) == 0x44);
	static_assert(offsetof(CmdArgs, argv) == 0x68);
	static_assert(offsetof(CmdArgs, text) == 0xA8);

	struct cmd_function_s
	{
		cmd_function_s* next;
		const char* name;
		void(__cdecl* function)();
	};

	enum DBSyncMode
	{
		DB_LOAD_ASYNC = 0x0,
		DB_LOAD_SYNC = 0x1,
		DB_LOAD_ASYNC_WAIT_ALLOC = 0x2,
		DB_LOAD_ASYNC_FORCE_FREE = 0x3,
		DB_LOAD_ASYNC_NO_SYNC_THREADS = 0x4,
	};

	struct XZoneInfo
	{
		const char* name;
		int allocFlags;
		int freeFlags;
	};

	struct StringTableCell
	{
		const char* string;
		int hash;
	};

	struct StringTable
	{
		const char* name;
		int columnCount;
		int rowCount;
		StringTableCell* values;
	};

	static_assert(sizeof(StringTable) == 0x18);

	enum netadrtype_t : int
	{
		NA_BOT = 0x0,
		NA_BAD = 0x1,
		NA_LOOPBACK = 0x2,
		NA_BROADCAST = 0x3,
		NA_IP = 0x4,
	};

	enum netsrc_t : int
	{
		NS_CLIENT1 = 0x0,
		NS_MAXCLIENTS = 0x1,
		NS_SERVER = 0x2,
		NS_PACKET = 0x3,
		NS_INVALID_NETSRC = 0x4,
	};

	enum svscmd_type : int
	{
		SV_CMD_CAN_IGNORE = 0x0,
		SV_CMD_RELIABLE = 0x1,
	};

	struct netadr_s
	{
		netadrtype_t type;

		union
		{
			uint8_t ip[4];
			uint32_t addr;
		};

		uint16_t port;
		netsrc_t localNetID;
		uint32_t addrHandleIndex;
	};
	static_assert(sizeof(netadr_s) == 0x14);
	static_assert(offsetof(netadr_s, addr) == 0x04);
	static_assert(offsetof(netadr_s, localNetID) == 0x0C);

	struct PartySettings
	{
		char __pad0[1];
	};

	struct PartyMember
	{
		std::uint8_t state;
		char __pad0[0x10 - sizeof(std::uint8_t)];
		char name[36];
		char __pad1[0x88 - 0x10 - 36];
		std::int16_t unrankedTeamSkill;
		char __padSkill[0x5048 - 0x88 - sizeof(std::int16_t)];
		std::uint64_t xuid;
		char __pad2[0x81C0 - 0x5048 - sizeof(std::uint64_t)];
	};
	static_assert(offsetof(PartyMember, state) == 0x0);
	static_assert(offsetof(PartyMember, name) == 0x10);
	static_assert(offsetof(PartyMember, xuid) == 0x5048);
	static_assert(sizeof(PartyMember) == 0x81C0);
	static_assert(offsetof(PartyMember, unrankedTeamSkill) == 0x88);

	struct PartyTeamGroup
	{
		std::uint8_t members[48];
		int memberCount;
		int skill;
		int team;
	};
	static_assert(offsetof(PartyTeamGroup, memberCount) == 48);
	static_assert(offsetof(PartyTeamGroup, skill) == 52);
	static_assert(offsetof(PartyTeamGroup, team) == 56);
	static_assert(sizeof(PartyTeamGroup) == 60);

	struct PartyTeamGroups
	{
		PartyTeamGroup groups[48];
		std::uint32_t count;
	};

	struct PartyActiveClient
	{
		std::uint32_t localClientNum;
	};
	static_assert(offsetof(PartyActiveClient, localClientNum) == 0x0);

	struct SessionData;

	struct PartyData
	{
		SessionData* session;
		char __pad0[0x250 - sizeof(SessionData*)];
		PartySettings settings;
		char __pad1[0x3F8 - 0x250 - sizeof(PartySettings)];
		PartyMember members[48];
		PartyTeamGroups teamGroups;
		netadr_s hostAddress;
		char __padHostAddress[0x1863BC - 0x18633C - sizeof(netadr_s)];
		std::uint8_t hostIndex;
		char __padHostIndex[0x186400 - 0x1863BC - sizeof(std::uint8_t)];
		PartyActiveClient activeClient;
		char __pad3[0x186430 - 0x186400 - sizeof(PartyActiveClient)];
		std::uint32_t launchDeadline;
		char __pad4[0x186480 - 0x186430 - sizeof(std::uint32_t)];
		std::uint32_t presenceSequence;
		char __pad5[0x186490 - 0x186480 - sizeof(std::uint32_t)];
		std::uint32_t hostState;
	};
	static_assert(offsetof(PartyData, session) == 0x0);
	static_assert(offsetof(PartyData, settings) == 0x250);
	static_assert(offsetof(PartyData, members) == 0x3F8);
	static_assert(offsetof(PartyData, teamGroups) == 0x1857F8);
	static_assert(offsetof(PartyData, teamGroups) + offsetof(PartyTeamGroups, count) == 0x186338);
	static_assert(offsetof(PartyData, hostAddress) == 0x18633C);
	static_assert(offsetof(PartyData, hostIndex) == 0x1863BC);
	static_assert(offsetof(PartyData, activeClient) == 0x186400);
	static_assert(offsetof(PartyData, launchDeadline) == 0x186430);
	static_assert(offsetof(PartyData, presenceSequence) == 0x186480);
	static_assert(offsetof(PartyData, hostState) == 0x186490);

#pragma pack(push, 1)
	// Native Session_Init / PartyAtomic descriptor (6FFD70 / 497EF0).
	struct PartySessionInfo
	{
		std::uint64_t id;
		std::uint8_t address[37];
		std::uint8_t key[16];
		std::uint8_t padding[3];
		std::uint32_t flags;
	};
	static_assert(sizeof(PartySessionInfo) == 68);
	static_assert(offsetof(PartySessionInfo, address) == 8);
	static_assert(offsetof(PartySessionInfo, key) == 45);
	static_assert(offsetof(PartySessionInfo, flags) == 64);

	struct SessionMember
	{
		std::uint64_t xuid;
		char __pad0[0x0C - sizeof(std::uint64_t)];
		netadr_s address;
		char __pad1[0x30 - 0x0C - sizeof(netadr_s)];
		std::uint8_t active;
		char __pad2[0x38 - 0x30 - sizeof(std::uint8_t)];
	};

	struct SessionData
	{
		char __pad0[0x30];
		std::uint8_t active;
		char __padActive[0x34 - 0x30 - sizeof(std::uint8_t)];
		std::uint64_t sessionId;
		std::uint8_t hostAddress;
		char __pad1[0x61 - 0x3C - sizeof(std::uint8_t)];
		std::uint8_t sessionKey;
		char __pad2[0x7C - 0x61 - sizeof(std::uint8_t)];
		std::uint32_t privateSlots;
		std::uint32_t publicSlots;
		char __pad3[0x90 - 0x80 - sizeof(std::uint32_t)];
		SessionMember members[48];
	};
#pragma pack(pop)
	static_assert(offsetof(SessionMember, address) == 0x0C);
	static_assert(offsetof(SessionMember, active) == 0x30);
	static_assert(sizeof(SessionMember) == 0x38);
	static_assert(offsetof(SessionData, active) == 0x30);
	static_assert(offsetof(SessionData, sessionId) == 0x34);
	static_assert(offsetof(SessionData, hostAddress) == 0x3C);
	static_assert(offsetof(SessionData, sessionKey) == 0x61);
	static_assert(offsetof(SessionData, privateSlots) == 0x7C);
	static_assert(offsetof(SessionData, publicSlots) == 0x80);
	static_assert(offsetof(SessionData, members) == 0x90);

	struct PartyAtomicJoinInfo
	{
		int state;
		int joinType;
		char __pad0[0x14 - 2 * sizeof(int)];
		PartySessionInfo sessionInfo;
		char __pad1[0x158 - 0x14 - sizeof(PartySessionInfo)];
		std::uint8_t addressValid;
		char __pad2[0x15C - 0x158 - sizeof(std::uint8_t)];
		netadr_s address;
		char __pad3[0x794 - 0x15C - sizeof(netadr_s)];
		std::uint8_t memberCount;
		std::uint8_t subPartyCount;
		std::uint8_t subPartySizes[48];
		char __pad4[0x7D8 - 0x796 - 48];
		int hasSecondaryLocalClient;
		char __pad5[0xA8A0 - 0x7D8 - sizeof(int)];
		int connectAttempts;
	};
	static_assert(offsetof(PartyAtomicJoinInfo, connectAttempts) == 0xA8A0);
	static_assert(offsetof(PartyAtomicJoinInfo, memberCount) == 0x794);
	static_assert(offsetof(PartyAtomicJoinInfo, subPartyCount) == 0x795);
	static_assert(offsetof(PartyAtomicJoinInfo, subPartySizes) == 0x796);
	static_assert(offsetof(PartyAtomicJoinInfo, hasSecondaryLocalClient) == 0x7D8);
	static_assert(offsetof(PartyAtomicJoinInfo, joinType) == 0x4);
	static_assert(offsetof(PartyAtomicJoinInfo, sessionInfo) == 0x14);
	static_assert(offsetof(PartyAtomicJoinInfo, addressValid) == 0x158);
	static_assert(offsetof(PartyAtomicJoinInfo, address) == 0x15C);

	struct ExternalStreamFile
	{
		char __pad0[0xE];
		std::uint16_t fileIndex;
	};
	static_assert(offsetof(ExternalStreamFile, fileIndex) == 0xE);
	static_assert(sizeof(ExternalStreamFile) == 0x10);

	struct FastfileExternalHeader
	{
		char __pad0[0x20];
		std::uint32_t imageFileCount;
		std::uint32_t soundFileCount;
	};
	static_assert(offsetof(FastfileExternalHeader, imageFileCount) == 0x20);
	static_assert(offsetof(FastfileExternalHeader, soundFileCount) == 0x24);
	static_assert(sizeof(FastfileExternalHeader) == 0x28);

	struct msg_t
	{
		int overflowed;
		int readOnly;
		char* data;
		char* splitData;
		int maxsize;
		int cursize;
		int splitSize;
		int readcount;
		int bit;
		int lastEntityRef;
		netsrc_t targetLocalNetID;
		int useZlib;
	};
	static_assert(sizeof(msg_t) == 0x38);
	static_assert(offsetof(msg_t, data) == 0x08);
	static_assert(offsetof(msg_t, cursize) == 0x1C);
	static_assert(offsetof(msg_t, targetLocalNetID) == 0x30);

	enum XAssetType
	{
		ASSET_TYPE_PHYSPRESET,
		ASSET_TYPE_SNDPHYSPRESET,
		ASSET_TYPE_SNDMUSICSET,
		ASSET_TYPE_PHYS_COLMAP,
		ASSET_TYPE_PHYSWATERPRESET,
		ASSET_TYPE_PHYS_WORLDMAP,
		ASSET_TYPE_PHYSCONSTRAINT,
		ASSET_TYPE_XANIM,
		ASSET_TYPE_XSURFSHARED,
		ASSET_TYPE_XMODELSURFS,
		ASSET_TYPE_XMODEL,
		ASSET_TYPE_XMODELBASE,
		ASSET_TYPE_MAYHEM,
		ASSET_TYPE_MATERIAL,
		ASSET_TYPE_COMPUTESHADER,
		ASSET_TYPE_VERTEXSHADER,
		ASSET_TYPE_HULLSHADER,
		ASSET_TYPE_DOMAINSHADER,
		ASSET_TYPE_PIXELSHADER,
		ASSET_TYPE_VERTEXDECL,
		ASSET_TYPE_TECHSET,
		ASSET_TYPE_IMAGE,
		ASSET_TYPE_SOUND,
		ASSET_TYPE_SOUNDSUBMIX,
		ASSET_TYPE_SNDCURVE,
		ASSET_TYPE_DISTCURVE,
		ASSET_TYPE_REVERBSENDCURVE,
		ASSET_TYPE_SNDCONTEXT,
		ASSET_TYPE_ALIASPARAMETERMODIFIER,
		ASSET_TYPE_ALIASCOMBATCONE,
		ASSET_TYPE_LOADED_SOUND,
		ASSET_TYPE_COL_MAP,  // ASSET_TYPE_COL_MAP_MP / ASSET_TYPE_COL_MAP_SP
		ASSET_TYPE_COM_MAP,
		ASSET_TYPE_GLASS_MAP,
		ASSET_TYPE_AIPATHS,
		ASSET_TYPE_NAVMESH,
		ASSET_TYPE_VEHICLE_TRACK,
		ASSET_TYPE_MAP_ENTS,
		ASSET_TYPE_FX_MAP,
		ASSET_TYPE_GFX_MAP,
		ASSET_TYPE_GFX_MAP_TRZONE,
		ASSET_TYPE_COL_MAP_TRZONE,
		ASSET_TYPE_IESPROFILE,
		ASSET_TYPE_LIGHTDEF,
		ASSET_TYPE_UI_MAP,
		ASSET_TYPE_ANIMCLASS,
		ASSET_TYPE_LOCALIZE,
		ASSET_TYPE_ATTACHMENT,
		ASSET_TYPE_WEAPON,
		ASSET_TYPE_SNDDRIVERGLOBALS,
		ASSET_TYPE_FX,
		ASSET_TYPE_IMPACTFX,
		ASSET_TYPE_SURFACEFX,
		ASSET_TYPE_AITYPE,
		ASSET_TYPE_MPTYPE,
		ASSET_TYPE_CHARACTER,
		ASSET_TYPE_XMODELALIAS,
		ASSET_TYPE_RAWFILE,
		ASSET_TYPE_SCRIPTFILE,
		ASSET_TYPE_STRINGTABLE,
		ASSET_TYPE_LEADERBOARDDEF,
		ASSET_TYPE_VIRTUALLEADERBOARDDEF,
		ASSET_TYPE_STRUCTUREDDATADEF,
		ASSET_TYPE_DDL,
		ASSET_TYPE_TRACER,
		ASSET_TYPE_VEHICLE,
		ASSET_TYPE_ADDON_MAP_ENTS,
		ASSET_TYPE_NETCONSTSTRINGS,
		ASSET_TYPE_REVERBPRESET,
		ASSET_TYPE_LUAFILE,
		ASSET_TYPE_SCRIPTABLE,
		ASSET_TYPE_EQUIPMENTSNDTABLE,
		ASSET_TYPE_VECTORFIELD,
		ASSET_TYPE_PARTICLESIMANIMATION,
		ASSET_TYPE_LASER,
		ASSET_TYPE_BEAM,
		ASSET_TYPE_SKELETONSCRIPT,
		ASSET_TYPE_CLUT,
		ASSET_TYPE_TTF,
		ASSET_TYPE_SPLINES,
		ASSET_TYPE_PHYSCLOTHTUNING,
		ASSET_TYPE_DLOGSCHEMA,
		ASSET_TYPE_DLOGROUTES,
		ASSET_TYPE_COUNT
	};

	struct RawFile
	{
		const char* name;
		int compressedLen;
		int len;
		const char* buffer;
	};

	static_assert(sizeof(RawFile) == 0x18);

	struct MapEnts
	{
		const char* name;
		char* entityString;
		int numEntityChars;
		// ...
	};
	static_assert(offsetof(MapEnts, entityString) == 0x8);
	static_assert(offsetof(MapEnts, numEntityChars) == 0x10);

	struct ScriptFile
	{
		const char* name;
		int compressedLen;
		int len;
		int bytecodeLen;
		const char* buffer;
		unsigned char* bytecode;
	};

	struct LuaFile
	{
		const char* name;
		int len;
		char strippingType;
		const char* buffer;
	};

	struct LocalizeEntry
	{
		const char* value;
		const char* name;
	}; static_assert(offsetof(LocalizeEntry, name) == 0x8);

	struct XAnimParts
	{
		const char* name;
		char __pad8[0xE - 0x8];
		std::uint16_t numframes;
		std::uint8_t flags;
		char __pad11[0x3C - 0x11];
		float framerate;
	};
	static_assert(offsetof(XAnimParts, numframes) == 0xE);
	static_assert(offsetof(XAnimParts, flags) == 0x10);
	static_assert(offsetof(XAnimParts, framerate) == 0x3C);

	struct FxEffectDef
	{
		const char* name;
		// ...
	};

	// MP 0x8B5040 strides primary lights by 0xA8 and passes the origin at +0x34.
	struct ComPrimaryLight
	{
		char __pad0[0xC];
		// MP 0x16C3E5 copies this into the per-light shader color.
		vec3_t color;
		char __pad1[0x1C];
		vec3_t origin;
		char __pad2[0x68];
	};
	static_assert(sizeof(ComPrimaryLight) == 0xA8);
	static_assert(offsetof(ComPrimaryLight, color) == 0xC);
	static_assert(offsetof(ComPrimaryLight, origin) == 0x34);

	struct ComWorld
	{
		const char* name;
		char __pad0[0x8];
		unsigned int primaryLightCount;
		ComPrimaryLight* primaryLights;
		char __pad1[0x10];
	};
	static_assert(sizeof(ComWorld) == 0x30);
	static_assert(offsetof(ComWorld, primaryLightCount) == 0x10);
	static_assert(offsetof(ComWorld, primaryLights) == 0x18);

	// Filled by MP 0xE63A0 (model at +0x8, placement origin at +0x28).
	struct GfxSceneModel
	{
		char __pad0[0x8];
		XModel* model;
		char __pad1[0x18];
		vec3_t origin;
		char __pad2[0x84];
	};
	static_assert(sizeof(GfxSceneModel) == 0xB8);
	static_assert(offsetof(GfxSceneModel, model) == 0x8);
	static_assert(offsetof(GfxSceneModel, origin) == 0x28);

	struct FxSpatialFrame
	{
		float quat[4];
		vec3_t origin;
	};
	static_assert(sizeof(FxSpatialFrame) == 0x1C);

	// FX effect updates copy frameNow (+0x94) to framePrev (+0xB0), e.g. MP 0x51B8A2.
	struct FxEffect
	{
		const FxEffectDef* def;
		char __pad0[0x8C];
		FxSpatialFrame frameNow;
		FxSpatialFrame framePrev;
		char __pad1[0x74];
	};
	static_assert(sizeof(FxEffect) == 0x140);
	static_assert(offsetof(FxEffect, frameNow) == 0x94);
	static_assert(offsetof(FxEffect, framePrev) == 0xB0);

	struct FxSystemLock;

	// MP FX_GetSystem (0x517710) strides by 0x900. MP 0x516970 walks
	// allEffectHandles from +0xA0 to +0xA8 under the lock at +0x100.
	struct FxSystem
	{
		FxEffect* effects;
		char __pad0[0x98];
		int firstActiveEffect;
		char __pad1[0x4];
		int firstFreeEffect;
		char __pad2[0x4];
		unsigned int* allEffectHandles;
		char __pad3[0x48];
		FxSystemLock* lock;
		char __pad4[0x7F8];
	};
	static_assert(sizeof(FxSystem) == 0x900);
	static_assert(offsetof(FxSystem, firstActiveEffect) == 0xA0);
	static_assert(offsetof(FxSystem, firstFreeEffect) == 0xA8);
	static_assert(offsetof(FxSystem, allEffectHandles) == 0xB0);
	static_assert(offsetof(FxSystem, lock) == 0x100);

	union XAssetHeader
	{
		void* data;
		Material* material;
		Font_s* font;
		RawFile* rawfile;
		ScriptFile* scriptfile;
		StringTable* stringTable;
		LuaFile* luaFile;
		LocalizeEntry* localize;
	};

	struct XAsset
	{
		XAssetType type;
		XAssetHeader header;
	};

	struct XAssetEntry
	{
		XAsset asset;
		unsigned short zoneIndex;
		volatile char inuseMask;
		unsigned int nextHash;
		unsigned int nextOverride;
		unsigned int nextPoolEntry;
	};
	static_assert(offsetof(XAssetEntry, zoneIndex) == 0x10);
	static_assert(offsetof(XAssetEntry, inuseMask) == 0x12);
	static_assert(offsetof(XAssetEntry, nextHash) == 0x14);
	static_assert(offsetof(XAssetEntry, nextOverride) == 0x18);
	static_assert(sizeof(XAssetEntry) == 0x20);

	enum scr_string_t
	{
		scr_string_t_dummy = 0x0,
	};

	struct scr_entref_t
	{
		unsigned short entnum;
		unsigned short classnum;
	};

	struct Weapon
	{
		unsigned short weaponIdx;
		char __pad0[0xA];
	};
	static_assert(sizeof(Weapon) == 0xC);

	typedef void(*BuiltinMethod)(scr_entref_t);
	typedef void(*BuiltinFunction)();

	enum
	{
		VAR_UNDEFINED = 0x0,
		VAR_BEGIN_REF = 0x1,
		VAR_POINTER = 0x1,
		VAR_STRING = 0x2,
		VAR_ISTRING = 0x3,
		VAR_VECTOR = 0x4,
		VAR_END_REF = 0x5,
		VAR_FLOAT = 0x5,
		VAR_INTEGER = 0x6,
		VAR_CODEPOS = 0x7,
		VAR_PRECODEPOS = 0x8,
		VAR_FUNCTION = 0x9,
		VAR_BUILTIN_FUNCTION = 0xA,
		VAR_BUILTIN_METHOD = 0xB,
		VAR_STACK = 0xC,
		VAR_ANIMATION = 0xD,
		VAR_PRE_ANIMATION = 0xE,
		VAR_THREAD = 0xF,
		VAR_NOTIFY_THREAD = 0x10,
		VAR_TIME_THREAD = 0x11,
		VAR_CHILD_THREAD = 0x12,
		VAR_OBJECT = 0x13,
		VAR_DEAD_ENTITY = 0x14,
		VAR_ENTITY = 0x15,
		VAR_ARRAY = 0x16,
		VAR_DEAD_THREAD = 0x17,
		VAR_COUNT = 0x18,
		VAR_FREE = 0x18,
		VAR_THREAD_LIST = 0x19,
		VAR_ENDON_LIST = 0x1A,
		VAR_BAD_TYPE = 0x1B,
		VAR_TOTAL_COUNT = 0x1C,
	};

	struct ScriptFunctions
	{
		int maxSize;
		int count;
		int* address;
	};

	struct VariableStackBuffer
	{
		const char* pos;
		unsigned __int16 size;
		unsigned __int16 bufLen;
		unsigned __int16 localId;
		char time;
		char buf[1];
	};

	union VariableUnion
	{
		int intValue;
		unsigned int uintValue;
		float floatValue;
		unsigned int stringValue;
		const float* vectorValue;
		const char* codePosValue;
		unsigned int pointerValue;
		VariableStackBuffer* stackValue;
		unsigned int entityOffset;
	};

	struct VariableValue
	{
		VariableUnion u;
		int type;
	};

	struct function_stack_t
	{
		const char* pos;
		unsigned int localId;
		unsigned int localVarCount;
		VariableValue* top;
		VariableValue* startTop;
	};

	struct function_frame_t
	{
		function_stack_t fs;
		int topType;
	};

	struct scrVmPub_t
	{
		unsigned int* localVars;
		VariableValue* maxstack;
		int function_count;
		function_frame_t* function_frame;
		VariableValue* top;
		unsigned int inparamcount;
		unsigned int outparamcount;
		function_frame_t function_frame_start[32];
		VariableValue stack[2048];
	};

	struct scr_classStruct_t
	{
		unsigned __int16 id;
		unsigned __int16 entArrayId;
		char charId;
		const char* name;
	};

	struct ObjectVariableChildren
	{
		unsigned __int16 firstChild;
		unsigned __int16 lastChild;
	};

	struct ObjectVariableValue_u_f
	{
		unsigned __int16 prev;
		unsigned __int16 next;
	};

	union ObjectVariableValue_u_o_u
	{
		unsigned __int16 size;
		unsigned __int16 entnum;
		unsigned __int16 nextEntId;
		unsigned __int16 self;
	};

	struct	ObjectVariableValue_u_o
	{
		unsigned __int16 refCount;
		ObjectVariableValue_u_o_u u;
	};

	union ObjectVariableValue_w
	{
		unsigned int type;
		unsigned int classnum;
		unsigned int notifyName;
		unsigned int waitTime;
		unsigned int parentLocalId;
	};

	struct ChildVariableValue_u_f
	{
		unsigned __int16 prev;
		unsigned __int16 next;
	};

	union ChildVariableValue_u
	{
		ChildVariableValue_u_f f;
		VariableUnion u;
	};

	struct ChildBucketMatchKeys_keys
	{
		unsigned __int16 name_hi;
		unsigned __int16 parentId;
	};

	union ChildBucketMatchKeys
	{
		ChildBucketMatchKeys_keys keys;
		unsigned int match;
	};

	struct ChildVariableValue
	{
		ChildVariableValue_u u;
		unsigned __int16 next;
		char type;
		char name_lo;
		ChildBucketMatchKeys k;
		unsigned __int16 nextSibling;
		unsigned __int16 prevSibling;
	};

	union ObjectVariableValue_u
	{
		ObjectVariableValue_u_f f;
		ObjectVariableValue_u_o o;
	};

	struct ObjectVariableValue
	{
		ObjectVariableValue_u u;
		ObjectVariableValue_w w;
	};

	struct scrVarGlob_t
	{
		ObjectVariableValue objectVariableValue[40960];
		ObjectVariableChildren objectVariableChildren[40960];
		unsigned __int16 childVariableBucket[65536];
		ChildVariableValue childVariableValue[384000];
	};

	enum errorParm_t : int32_t
	{
		ERR_FATAL = 0,
		ERR_DROP = 1,
		ERR_SERVERDISCONNECT = 2,
		ERR_DISCONNECT = 3,
		ERR_SCRIPT = 4,
		ERR_SCRIPT_DROP = 5,
		ERR_LOCALIZATION = 6,
		ERR_MAPLOADERRORSUMMARY = 7,
	};

	namespace sp
	{
		struct playerState_s
		{
			// ... incomplete
		};

		struct gclient_s
		{
			char __pad0[0xF24C];
			int autoMantle;
			int sprintCancel;
			char __padF254[0xF258 - 0xF254];
			int flags;

			// ... incomplete
		};

		struct gentity_s
		{
			char __pad0[0x1C0];
			gclient_s* client;
			char __pad1C8[0x210 - 0x1C8];
			int flags;
			char __pad214[0x22C - 0x214];
			int health;
			char __pad230[0x400 - 0x230];
		};
		static_assert(sizeof(gentity_s) == 0x400);
		static_assert(offsetof(gentity_s, client) == 0x1C0);
		static_assert(offsetof(gentity_s, flags) == 0x210);
		static_assert(offsetof(gentity_s, health) == 0x22C);
		static_assert(offsetof(gclient_s, autoMantle) == 0xF24C);
		static_assert(offsetof(gclient_s, sprintCancel) == 0xF250);
		static_assert(offsetof(gclient_s, flags) == 0xF258);

		struct XZone
		{
			char __pad0[0x328];
			char name[0x40];
			int flags;
			char __pad1[0x12C];
		};
		static_assert(offsetof(XZone, name) == 0x328);
		static_assert(offsetof(XZone, flags) == 0x368);
		static_assert(sizeof(XZone) == 0x498);
	}

	namespace mp
	{
		struct weaponState_t
		{
			unsigned int weapAnim;
			char __pad4[0x24 - 0x4];
		};
		static_assert(sizeof(weaponState_t) == 0x24);

		struct playerState_s
		{
			char clientNum;
			bool cursorHintDualWield;
			uint8_t pm_type;
			char __pad3[0x6C - 0x3];
			std::uint32_t flags;
			char __pad70[0x84 - 0x70];
			vec3_t origin;
			char __pad90[0x240 - 0x90];
			vec3_t viewangles;
			char __pad24C[0x2C8 - 0x24C];
			int health;
			char __pad2CC[0x3E8 - 0x2CC];
			weaponState_t weaponState[2];
			char __pad430[0x5F4 - 0x430];
			unsigned int weapFlags;

			// ... incomplete
		};
		static_assert(offsetof(playerState_s, flags) == 0x6C);
		static_assert(offsetof(playerState_s, origin) == 0x84);
		static_assert(offsetof(playerState_s, viewangles) == 0x240);
		static_assert(offsetof(playerState_s, health) == 0x2C8);
		static_assert(offsetof(playerState_s, weaponState) == 0x3E8);
		static_assert(offsetof(playerState_s, weapFlags) == 0x5F4);

		struct cg_t
		{
			playerState_s predictedPlayerState;
			char __pad5F8[0x1E6B7C - sizeof(playerState_s)];
			int time;
			char __pad1E6B80[0x261200 - 0x1E6B80];
			Weapon previousWeapon;
		};
		static_assert(offsetof(cg_t, time) == 0x1E6B7C);
		static_assert(offsetof(cg_t, previousWeapon) == 0x261200);

		struct viewModelInfo_t
		{
			DObj* model;
			char __pad8[0x18 - 0x8];
			unsigned int weapAnim;
			char __pad1C[0x430 - 0x1C];
		};
		static_assert(offsetof(viewModelInfo_t, weapAnim) == 0x18);
		static_assert(sizeof(viewModelInfo_t) == 0x430);

		struct gclient_s
		{
			playerState_s ps;
			char __pad0[0x5AB8 - sizeof(playerState_s)];
			int team;
			char __pad5ABC[0x5BFC - 0x5ABC];
			int score;
			char __pad5C00[0x5DFC - 0x5C00];
			int flags;

			// ... incomplete
		};
		static_assert(offsetof(gclient_s, team) == 0x5AB8);
		static_assert(offsetof(gclient_s, score) == 0x5BFC);
		static_assert(offsetof(gclient_s, flags) == 0x5DFC);

		struct gagent_s;

		struct gentity_s
		{
			char __pad0[0xA];
			std::uint8_t eType;
			char __padB[0x94 - 0xB];
			Weapon weapon;
			char __padA0[0x154 - 0xA0];
			std::uint16_t linkInfo;
			char __pad156[0x1C4 - 0x156];
			std::uint32_t clientMask[2];
			char __pad1CC[0x200 - 0x1CC];
			bool linked;
			char __pad201;
			std::uint16_t svFlags;
			char __pad204[0x234 - 0x204];
			vec3_t currentOrigin;
			char __pad240[0x258 - 0x240];
			gclient_s* client;
			char __pad260[0x268 - 0x260];
			gagent_s* agent;
			char __pad270[0x2B8 - 0x270];
			int flags;
			char __pad2BC[0x2DC - 0x2BC];
			int health;
			char __pad2E0[0x408 - 0x2E0];
			int useCount;
			char __pad40C[0x418 - 0x40C];
		};
		static_assert(sizeof(gentity_s) == 0x418);
		static_assert(offsetof(gentity_s, eType) == 0xA);
		static_assert(offsetof(gentity_s, weapon) == 0x94);
		static_assert(offsetof(gentity_s, linkInfo) == 0x154);
		static_assert(offsetof(gentity_s, clientMask) == 0x1C4);
		static_assert(offsetof(gentity_s, linked) == 0x200);
		static_assert(offsetof(gentity_s, svFlags) == 0x202);
		static_assert(offsetof(gentity_s, currentOrigin) == 0x234);
		static_assert(offsetof(gentity_s, client) == 0x258);
		static_assert(offsetof(gentity_s, agent) == 0x268);
		static_assert(offsetof(gentity_s, flags) == 0x2B8);
		static_assert(offsetof(gentity_s, health) == 0x2DC);
		static_assert(offsetof(gentity_s, useCount) == 0x408);

		struct client_t
		{
			int state;
			char __pad0[0x30 - 0x04];
			netadr_s remoteAddress;
			int qport;
			char __pad1[0x938 - 0x48];
			char userinfo[0x400];
			std::uint32_t reliableSequence;
			std::uint32_t reliableAcknowledge;
			char __padD40[0x41DF0 - 0xD40];
			gentity_s* gentity;
			char name[36];
			char __pad41E1C[0x41E20 - 0x41E1C];
			int lastPacketTime;
			int lastConnectTime;
			char __pad41E28[0x41E30 - 0x41E28];
			int ping;
			char __pad41E34[0x41E40 - 0x41E34];
			int rate;
			int pureAuthentic;
			char __pad3[0x4213C - 0x41E48];
			char guid[17];
			char __pad4214D[0x42158 - 0x4214D];
			int testClient;
			char __pad4[0x11E870 - 0x4215C];
		};
		static_assert(sizeof(client_t) == 0x11E870);
		static_assert(offsetof(client_t, state) == 0x00000);
		static_assert(offsetof(client_t, remoteAddress) == 0x00030);
		static_assert(offsetof(client_t, qport) == 0x00044);
		static_assert(offsetof(client_t, userinfo) == 0x938);
		static_assert(offsetof(client_t, reliableSequence) == 0xD38);
		static_assert(offsetof(client_t, reliableAcknowledge) == 0xD3C);
		static_assert(offsetof(client_t, gentity) == 0x41DF0);
		static_assert(offsetof(client_t, name) == 0x41DF8);
		static_assert(offsetof(client_t, lastPacketTime) == 0x41E20);
		static_assert(offsetof(client_t, lastConnectTime) == 0x41E24);
		static_assert(offsetof(client_t, ping) == 0x41E30);
		static_assert(offsetof(client_t, rate) == 0x41E40);
		static_assert(offsetof(client_t, pureAuthentic) == 0x41E44);
		static_assert(offsetof(client_t, guid) == 0x4213C);
		static_assert(offsetof(client_t, testClient) == 0x42158);

		struct XZone
		{
			char __pad0[0x340];
			char name[0x40];
			int flags;
			char __pad1[0x22C];
		};
		static_assert(offsetof(XZone, name) == 0x340);
		static_assert(offsetof(XZone, flags) == 0x380);
		static_assert(sizeof(XZone) == 0x5B0);
	}

	namespace hks
	{
		struct lua_State;
		struct HashTable;
		struct cclosure;

		struct GenericChunkHeader
		{
			unsigned __int64 m_flags;
		};

		struct ChunkHeader : GenericChunkHeader
		{
			ChunkHeader* m_next;
		};

		struct UserData : ChunkHeader
		{
			unsigned __int64 m_envAndSizeOffsetHighBits;
			unsigned __int64 m_metaAndSizeOffsetLowBits;
			char m_data[8];
		};

		struct InternString
		{
			unsigned __int64 m_flags;
			unsigned __int64 m_lengthbits;
			unsigned int m_hash;
			char m_data[30];
		};

		union HksValue
		{
			cclosure* cClosure;
			void* closure;
			UserData* userData;
			HashTable* table;
			void* tstruct;
			InternString* str;
			void* thread;
			void* ptr;
			float number;
			long long i64;
			unsigned long long ui64;
			unsigned int native;
			bool boolean;
		};

		enum HksObjectType
		{
			TANY = 0xFFFFFFFE,
			TNONE = 0xFFFFFFFF,
			TNIL = 0x0,
			TBOOLEAN = 0x1,
			TLIGHTUSERDATA = 0x2,
			TNUMBER = 0x3,
			TSTRING = 0x4,
			TTABLE = 0x5,
			TFUNCTION = 0x6,  // idk
			TUSERDATA = 0x7,
			TTHREAD = 0x8,
			TIFUNCTION = 0x9, // Lua function
			TCFUNCTION = 0xA, // C function
			TUI64 = 0xB,
			TSTRUCT = 0xC,
			NUM_TYPE_OBJECTS = 0xE,
		};

		struct HksObject
		{
			HksObjectType t;
			HksValue v;
		};

		const struct hksInstruction
		{
			unsigned int code;
		};

		struct ActivationRecord
		{
			HksObject* m_base;
			const hksInstruction* m_returnAddress;
			__int16 m_tailCallDepth;
			__int16 m_numVarargs;
			int m_numExpectedReturns;
		};

		struct CallStack
		{
			ActivationRecord* m_records;
			ActivationRecord* m_lastrecord;
			ActivationRecord* m_current;
			const hksInstruction* m_current_lua_pc;
			const hksInstruction* m_hook_return_addr;
			int m_hook_level;
		};

		struct ApiStack
		{
			HksObject* top;
			HksObject* base;
			HksObject* alloc_top;
			HksObject* bottom;
		};

		struct UpValue : ChunkHeader
		{
			HksObject m_storage;
			HksObject* loc;
			UpValue* m_next;
		};

		struct CallSite
		{
			_SETJMP_FLOAT128 m_jumpBuffer[16];
			CallSite* m_prev;
		};

		enum Status
		{
			NEW = 0x1,
			RUNNING = 0x2,
			YIELDED = 0x3,
			DEAD_ERROR = 0x4,
		};

		enum HksError
		{
			HKS_NO_ERROR = 0x0,
			HKS_ERRSYNTAX = 0xFFFFFFFC,
			HKS_ERRFILE = 0xFFFFFFFB,
			HKS_ERRRUN = 0xFFFFFF9C,
			HKS_ERRMEM = 0xFFFFFF38,
			HKS_ERRERR = 0xFFFFFED4,
			HKS_THROWING_ERROR = 0xFFFFFE0C,
			HKS_GC_YIELD = 0x1,
		};

		struct lua_Debug
		{
			int event;
			char __pad0[4];
			const char* name;
			char name_buffer[16];
			const char* namewhat;
			const char* what;
			const char* source;
			int currentline;
			int nups;
			int nparams;
			int ishksfunc;
			int linedefined;
			int lastlinedefined;
			char short_src[512];
			int callstack_level;
			int is_tail_call;
			char __pad1[8];
		};
		static_assert(sizeof(lua_Debug) == 0x260);

		using lua_function = int(__fastcall*)(lua_State*);

		struct luaL_Reg
		{
			const char* name;
			lua_function function;
		};

		struct Node
		{
			HksObject m_key;
			HksObject m_value;
		};

		struct Metatable
		{
		};

		struct HashTable : ChunkHeader
		{
			Metatable* m_meta;
			unsigned int m_version;
			unsigned int m_mask;
			Node* m_hashPart;
			HksObject* m_arrayPart;
			unsigned int m_arraySize;
			Node* m_freeNode;
		};

		struct cclosure : ChunkHeader
		{
			lua_function m_function;
			HashTable* m_env;
			__int16 m_numUpvalues;
			__int16 m_flags;
			InternString* m_name;
			HksObject m_upvalues[1];
		};

		enum HksCompilerSettings_BytecodeSharingFormat
		{
			BYTECODE_DEFAULT = 0x0,
			BYTECODE_INPLACE = 0x1,
			BYTECODE_REFERENCED = 0x2,
		};

		enum HksCompilerSettings_IntLiteralOptions
		{
			INT_LITERALS_NONE = 0x0,
			INT_LITERALS_LUD = 0x1,
			INT_LITERALS_32BIT = 0x1,
			INT_LITERALS_UI64 = 0x2,
			INT_LITERALS_64BIT = 0x2,
			INT_LITERALS_ALL = 0x3,
		};

		struct HksCompilerSettings
		{
			int m_emitStructCode;
			const char** m_stripNames;
			int m_emitGlobalMemoization;
			int _m_isHksGlobalMemoTestingMode;
			HksCompilerSettings_BytecodeSharingFormat m_bytecodeSharingFormat;
			HksCompilerSettings_IntLiteralOptions m_enableIntLiterals;
			int(__fastcall* m_debugMap)(const char*, int);
		};

		enum HksBytecodeSharingMode
		{
			HKS_BYTECODE_SHARING_OFF = 0x0,
			HKS_BYTECODE_SHARING_ON = 0x1,
			HKS_BYTECODE_SHARING_SECURE = 0x2,
		};

		struct HksGcWeights
		{
			int m_removeString;
			int m_finalizeUserdataNoMM;
			int m_finalizeUserdataGcMM;
			int m_cleanCoroutine;
			int m_removeWeak;
			int m_markObject;
			int m_traverseString;
			int m_traverseUserdata;
			int m_traverseCoroutine;
			int m_traverseWeakTable;
			int m_freeChunk;
			int m_sweepTraverse;
		};

		struct GarbageCollector_Stack
		{
			void* m_storage;
			unsigned int m_numEntries;
			unsigned int m_numAllocated;
		};

		struct ProtoList
		{
			void** m_protoList;
			unsigned __int16 m_protoSize;
			unsigned __int16 m_protoAllocSize;
		};

		struct GarbageCollector
		{
			int m_target;
			int m_stepsLeft;
			int m_stepLimit;
			HksGcWeights m_costs;
			int m_unit;
			_SETJMP_FLOAT128(*m_jumpPoint)[16];
			lua_State* m_mainState;
			lua_State* m_finalizerState;
			void* m_memory;
			int m_phase;
			GarbageCollector_Stack m_resumeStack;
			GarbageCollector_Stack m_greyStack;
			GarbageCollector_Stack m_remarkStack;
			GarbageCollector_Stack m_weakStack;
			int m_finalizing;
			HksObject m_safeTableValue;
			lua_State* m_startOfStateStackList;
			lua_State* m_endOfStateStackList;
			lua_State* m_currentState;
			HksObject m_safeValue;
			void* m_compiler;
			void* m_bytecodeReader;
			void* m_bytecodeWriter;
			int m_pauseMultiplier;
			int m_stepMultiplier;
			bool m_stopped;
			int(__fastcall* m_gcPolicy)(lua_State*);
			unsigned __int64 m_pauseTriggerMemoryUsage;
			int m_stepTriggerCountdown;
			unsigned int m_stringTableIndex;
			unsigned int m_stringTableSize;
			UserData* m_lastBlackUD;
			UserData* m_activeUD;
		};

		enum MemoryManager_ChunkColor
		{
			RED = 0x0,
			BLACK = 0x1,
		};

		struct ChunkList
		{
			ChunkHeader m_prevToStart;
		};

		enum Hks_DeleteCheckingMode
		{
			HKS_DELETE_CHECKING_OFF = 0x0,
			HKS_DELETE_CHECKING_ACCURATE = 0x1,
			HKS_DELETE_CHECKING_SAFE = 0x2,
		};

		struct MemoryManager
		{
			void* (__fastcall* m_allocator)(void*, void*, unsigned __int64, unsigned __int64);
			void* m_allocatorUd;
			MemoryManager_ChunkColor m_chunkColor;
			unsigned __int64 m_used;
			unsigned __int64 m_highwatermark;
			ChunkList m_allocationList;
			ChunkList m_sweepList;
			ChunkHeader* m_lastKeptChunk;
			lua_State* m_state;
			ChunkList m_deletedList;
			int m_deleteMode;
			Hks_DeleteCheckingMode m_deleteCheckingMode;
		};

		struct StaticStringCache
		{
			HksObject m_objects[41];
		};

		enum HksBytecodeEndianness
		{
			HKS_BYTECODE_DEFAULT_ENDIAN = 0x0,
			HKS_BYTECODE_BIG_ENDIAN = 0x1,
			HKS_BYTECODE_LITTLE_ENDIAN = 0x2,
		};

		struct RuntimeProfileData_Stats
		{
			unsigned __int64 hksTime;
			unsigned __int64 callbackTime;
			unsigned __int64 gcTime;
			unsigned __int64 cFinalizerTime;
			unsigned __int64 compilerTime;
			unsigned int hkssTimeSamples;
			unsigned int callbackTimeSamples;
			unsigned int gcTimeSamples;
			unsigned int compilerTimeSamples;
			unsigned int num_newuserdata;
			unsigned int num_tablerehash;
			unsigned int num_pushstring;
			unsigned int num_pushcfunction;
			unsigned int num_newtables;
		};

		struct RuntimeProfileData
		{
			__int64 stackDepth;
			__int64 callbackDepth;
			unsigned __int64 lastTimer;
			RuntimeProfileData_Stats frameStats;
			unsigned __int64 gcStartTime;
			unsigned __int64 finalizerStartTime;
			unsigned __int64 compilerStartTime;
			unsigned __int64 compilerStartGCTime;
			unsigned __int64 compilerStartGCFinalizerTime;
			unsigned __int64 compilerCallbackStartTime;
			__int64 compilerDepth;
			void* outFile;
			lua_State* rootState;
		};

		struct HksGlobal
		{
			MemoryManager m_memory;
			GarbageCollector m_collector;
			StringTable m_stringTable;
			HksBytecodeSharingMode m_bytecodeSharingMode;
			unsigned int m_tableVersionInitializer;
			HksObject m_registry;
			ProtoList m_protoList;
			HashTable* m_structProtoByName;
			ChunkList m_userDataList;
			lua_State* m_root;
			StaticStringCache m_staticStringCache;
			void* m_debugger;
			void* m_profiler;
			RuntimeProfileData m_runProfilerData;
			HksCompilerSettings m_compilerSettings;
			int(__fastcall* m_panicFunction)(lua_State*);
			void* m_luaplusObjectList;
			int m_heapAssertionFrequency;
			int m_heapAssertionCount;
			void (*m_logFunction)(lua_State*, const char*, ...);
			HksBytecodeEndianness m_bytecodeDumpEndianness;
		};

		struct lua_State : ChunkHeader
		{
			HksGlobal* m_global;
			CallStack m_callStack;
			ApiStack m_apistack;
			UpValue* pending;
			HksObject globals;
			HksObject m_cEnv;
			CallSite* m_callsites;
			int m_numberOfCCalls;
			void* m_context;
			InternString* m_name;
			lua_State* m_nextState;
			lua_State* m_nextStateStack;
			Status m_status;
			HksError m_error;
		};
	}
#ifdef __cplusplus
}
#endif
