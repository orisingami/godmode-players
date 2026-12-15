// GodModeMenu.asi - plugin nativo para GTA IV (SDK de zolika1351), como el ZMenuIV.
// F9 abre/cierra el menu. Flechas arriba/abajo para elegir, Enter para dar o quitar god mode,
// Backspace tambien cierra. Entradas del menu:
//   - Yo (mi personaje)
//   - Jugadores de red nativos de la sesion (si el juego los expone)
//   - Peds cercanos (en muchos mods multijugador, como GTA Connected, los otros jugadores son peds)
//   - Quitar god mode a todos
// El god mode sobre otros se aplica en TU juego: si el otro jugador recibe el dano en su PC, puede no protegerlo.

#include "../../../include/IVSDK.cpp"
#include <vector>
#include <set>
#include <algorithm>
#include <cstdio>
#include <cmath>
#include <cstdarg>
#include <cstring>

namespace
{
	// ---- log de diagnostico: se escribe GodModeMenu.log en la carpeta del juego ----
	void Log(const char* fmt, ...)
	{
		static char path[MAX_PATH] = {};
		if (!path[0])
		{
			GetModuleFileNameA(NULL, path, MAX_PATH);
			char* slash = strrchr(path, '\\');
			if (slash) *(slash + 1) = 0;
			strcat_s(path, "GodModeMenu.log");
		}
		FILE* f = NULL;
		if (fopen_s(&f, path, "a") != 0 || !f) return;
		SYSTEMTIME t;
		GetLocalTime(&t);
		fprintf(f, "[%02d:%02d:%02d] ", t.wHour, t.wMinute, t.wSecond);
		va_list ap;
		va_start(ap, fmt);
		vfprintf(f, fmt, ap);
		va_end(ap);
		fprintf(f, "\n");
		fclose(f);
	}

	enum EntryKind { KIND_SELF, KIND_NET, KIND_PED, KIND_REMOVE_ALL };

	struct Entry
	{
		EntryKind kind;
		int handle;     // handle del ped
		int netIndex;   // indice de jugador de red, -1 si no aplica
		float dist;
		char label[64];
	};

	const float NEARBY_RADIUS = 150.0f;
	const int MAX_NEARBY = 30;
	const int MAX_NET_PLAYERS = 32;
	const int VISIBLE_ROWS = 16;

	bool menuOpen = false;
	int selected = 0;
	int scanCounter = 1000;
	bool selfGod = false;
	std::vector<Entry> entries;
	std::set<int> godPeds;
	std::set<int> godNet;
	bool prevKey[256] = {};

	// ---- input ----
	bool GameHasFocus()
	{
		HWND fg = GetForegroundWindow();
		if (!fg) return false;
		DWORD pid = 0;
		GetWindowThreadProcessId(fg, &pid);
		return pid == GetCurrentProcessId();
	}

	// true solo en el frame en que se aprieta la tecla; actualiza el estado previo siempre
	bool KeyPressed(int vk, bool focus)
	{
		bool down = focus && (GetAsyncKeyState(vk) & 0x8000) != 0;
		bool pressed = down && !prevKey[vk];
		prevKey[vk] = down;
		return pressed;
	}

	// ---- helpers del juego ----
	int GetMyPlayerIndex()
	{
		return Scripting::CONVERT_INT_TO_PLAYERINDEX(Scripting::GET_PLAYER_ID());
	}

	int GetMyPed()
	{
		Scripting::Ped ped = 0;
		Scripting::GET_PLAYER_CHAR(GetMyPlayerIndex(), &ped);
		return (int)ped;
	}

	void SetPedGod(int handle, bool on)
	{
		if (handle == 0 || !Scripting::DOES_CHAR_EXIST(handle)) return;
		Scripting::SET_CHAR_INVINCIBLE(handle, on);
		Scripting::SET_CHAR_PROOFS(handle, on, on, on, on, on);
	}

	bool IsGod(const Entry& e)
	{
		switch (e.kind)
		{
		case KIND_SELF: return selfGod;
		case KIND_NET:  return godNet.count(e.netIndex) > 0 || godPeds.count(e.handle) > 0;
		case KIND_PED:  return godPeds.count(e.handle) > 0;
		default: return false;
		}
	}

	void RemoveAll()
	{
		for (int h : godPeds) SetPedGod(h, false);
		godPeds.clear();

		for (int idx : godNet) Scripting::SET_PLAYER_INVINCIBLE(idx, false);
		godNet.clear();

		if (selfGod)
		{
			SetPedGod(GetMyPed(), false);
			Scripting::SET_PLAYER_INVINCIBLE(GetMyPlayerIndex(), false);
			selfGod = false;
		}
	}

	void ToggleEntry(const Entry& e)
	{
		switch (e.kind)
		{
		case KIND_SELF:
			selfGod = !selfGod;
			if (!selfGod)
			{
				SetPedGod(GetMyPed(), false);
				Scripting::SET_PLAYER_INVINCIBLE(GetMyPlayerIndex(), false);
			}
			break;

		case KIND_NET:
			if (IsGod(e))
			{
				godNet.erase(e.netIndex);
				godPeds.erase(e.handle);
				Scripting::SET_PLAYER_INVINCIBLE(e.netIndex, false);
				SetPedGod(e.handle, false);
			}
			else
			{
				godNet.insert(e.netIndex);
				godPeds.insert(e.handle);
			}
			break;

		case KIND_PED:
			if (IsGod(e))
			{
				godPeds.erase(e.handle);
				SetPedGod(e.handle, false);
			}
			else
			{
				godPeds.insert(e.handle);
			}
			break;

		case KIND_REMOVE_ALL:
			RemoveAll();
			break;
		}
	}

	void Rescan()
	{
		// conserva la seleccion por handle para que no salte al reordenar
		int keepKind = -1, keepHandle = 0, keepNet = -1;
		if (selected >= 0 && selected < (int)entries.size())
		{
			keepKind = entries[selected].kind;
			keepHandle = entries[selected].handle;
			keepNet = entries[selected].netIndex;
		}

		entries.clear();
		int myPed = GetMyPed();

		Entry self = {};
		self.kind = KIND_SELF; self.handle = myPed; self.netIndex = -1;
		snprintf(self.label, sizeof(self.label), "Yo (mi personaje)");
		entries.push_back(self);

		// jugadores de red nativos
		std::vector<int> netHandles;
		if (Scripting::IS_NETWORK_GAME_RUNNING())
		{
			int myIndex = GetMyPlayerIndex();
			for (int i = 0; i < MAX_NET_PLAYERS; i++)
			{
				if (i == myIndex) continue;
				if (!Scripting::IS_NETWORK_PLAYER_ACTIVE(i)) continue;

				Scripting::Ped ped = 0;
				Scripting::GET_PLAYER_CHAR(i, &ped);
				if (ped == 0 || !Scripting::DOES_CHAR_EXIST(ped)) continue;

				const char* name = Scripting::GET_PLAYER_NAME(i);
				Entry e = {};
				e.kind = KIND_NET; e.handle = (int)ped; e.netIndex = i;
				snprintf(e.label, sizeof(e.label), "%s", (name && name[0]) ? name : "Jugador");
				entries.push_back(e);
				netHandles.push_back((int)ped);
			}
		}

		// peds cercanos
		float mx = 0, my = 0, mz = 0;
		Scripting::GET_CHAR_COORDINATES(myPed, &mx, &my, &mz);

		std::vector<Entry> nearby;
		auto pool = CPools::ms_pPedPool;
		if (pool)
		{
			for (uint32_t i = 0; i < pool->m_nCount; i++)
			{
				auto ped = pool->Get(i);
				if (!ped) continue;

				int handle = (int)pool->GetIndex(ped);
				if (handle == myPed) continue;
				if (!Scripting::DOES_CHAR_EXIST(handle)) continue;
				if (std::find(netHandles.begin(), netHandles.end(), handle) != netHandles.end()) continue;

				float px = 0, py = 0, pz = 0;
				Scripting::GET_CHAR_COORDINATES(handle, &px, &py, &pz);
				float dx = px - mx, dy = py - my, dz = pz - mz;
				float dist = sqrtf(dx * dx + dy * dy + dz * dz);
				if (dist > NEARBY_RADIUS) continue;

				Entry e = {};
				e.kind = KIND_PED; e.handle = handle; e.netIndex = -1; e.dist = dist;
				snprintf(e.label, sizeof(e.label), "Ped %d  -  %.0f m", handle, dist);
				nearby.push_back(e);
			}
		}
		std::sort(nearby.begin(), nearby.end(), [](const Entry& a, const Entry& b) { return a.dist < b.dist; });
		if ((int)nearby.size() > MAX_NEARBY) nearby.resize(MAX_NEARBY);
		for (auto& e : nearby) entries.push_back(e);

		Log("Rescan: jugadores de red=%d, peds cercanos=%d, IS_NETWORK_GAME_RUNNING=%d",
			(int)netHandles.size(), (int)nearby.size(), (int)Scripting::IS_NETWORK_GAME_RUNNING());

		Entry rem = {};
		rem.kind = KIND_REMOVE_ALL; rem.handle = 0; rem.netIndex = -1;
		snprintf(rem.label, sizeof(rem.label), ">> Quitar god mode a todos <<");
		entries.push_back(rem);

		// restaura la seleccion
		selected = 0;
		for (int i = 0; i < (int)entries.size(); i++)
		{
			if ((int)entries[i].kind == keepKind && entries[i].handle == keepHandle && entries[i].netIndex == keepNet)
			{
				selected = i;
				break;
			}
		}
	}

	// ---- dibujo con natives ----
	void DrawLabel(float x, float y, const char* text, int r, int g, int b)
	{
		Scripting::SET_TEXT_FONT(0);
		Scripting::SET_TEXT_SCALE(0.25f, 0.33f);
		Scripting::SET_TEXT_COLOUR(r, g, b, 255);
		Scripting::SET_TEXT_DROPSHADOW(true, 0, 0, 0, 255);
		Scripting::SET_TEXT_BACKGROUND(false);
		Scripting::SET_TEXT_PROPORTIONAL(true);
		Scripting::SET_TEXT_CENTRE(false);
		Scripting::SET_TEXT_WRAP(0.0f, 1.0f);
		Scripting::DISPLAY_TEXT_WITH_LITERAL_STRING(x, y, "STRING", text);
	}

	void DrawMenu()
	{
		int total = (int)entries.size();
		int rows = total < VISIBLE_ROWS ? total : VISIBLE_ROWS;

		int first = 0;
		if (total > VISIBLE_ROWS)
		{
			first = selected - VISIBLE_ROWS / 2;
			if (first < 0) first = 0;
			if (first > total - VISIBLE_ROWS) first = total - VISIBLE_ROWS;
		}

		const float left = 0.03f, top = 0.20f, width = 0.30f, rowH = 0.027f, headerH = 0.075f;
		float height = headerH + rows * rowH + 0.012f;

		// DRAW_RECT usa centro y tamano
		Scripting::DRAW_RECT(left + width / 2.0f, top + height / 2.0f, width, height, 0, 0, 0, 175);
		DrawLabel(left + 0.010f, top + 0.008f, "GOD MODE  (F9 cierra)", 255, 255, 255);
		DrawLabel(left + 0.010f, top + 0.034f, "Arriba/Abajo: elegir   Enter: dar/quitar", 190, 190, 190);

		for (int r = 0; r < rows; r++)
		{
			int i = first + r;
			float y = top + headerH + r * rowH;

			if (i == selected)
				Scripting::DRAW_RECT(left + width / 2.0f, y + rowH / 2.0f - 0.002f, width - 0.008f, rowH, 60, 90, 170, 190);

			char line[96];
			bool god = IsGod(entries[i]);
			snprintf(line, sizeof(line), "%s%s", entries[i].label, god ? "   [GOD]" : "");

			if (god) DrawLabel(left + 0.012f, y, line, 120, 255, 120);
			else     DrawLabel(left + 0.012f, y, line, 255, 255, 255);
		}
	}

	// ---- bucle principal (una vez por frame) ----
	void ProcessGodMenu()
	{
		bool focus = GameHasFocus();

		static int ticks = 0;
		if (ticks == 0 || ticks == 600 || ticks % 6000 == 0)
			Log("ProcessGodMenu corriendo (frame %d, foco=%d)", ticks, (int)focus);
		ticks++;

		static bool loggedNoFocus = false;
		if (!focus && !loggedNoFocus && (GetAsyncKeyState(VK_F9) & 0x8000))
		{
			Log("F9 apretada pero la ventana del juego no tiene el foco");
			loggedNoFocus = true;
		}

		bool f9 = KeyPressed(VK_F9, focus);
		if (KeyPressed(VK_INSERT, focus)) f9 = true; // Insert tambien abre/cierra el menu
		bool up = KeyPressed(VK_UP, focus);
		bool down = KeyPressed(VK_DOWN, focus);
		bool enter = KeyPressed(VK_RETURN, focus);
		bool back = KeyPressed(VK_BACK, focus);

		if (f9) { menuOpen = !menuOpen; scanCounter = 1000; Log("Tecla del menu detectada, menuOpen=%d", (int)menuOpen); }
		if (back && menuOpen) menuOpen = false;

		// reaplica el god mode todos los frames para que no se pierda
		if (selfGod)
		{
			SetPedGod(GetMyPed(), true);
			Scripting::SET_PLAYER_INVINCIBLE(GetMyPlayerIndex(), true);
		}
		for (auto it = godPeds.begin(); it != godPeds.end();)
		{
			if (!Scripting::DOES_CHAR_EXIST(*it)) it = godPeds.erase(it);
			else { SetPedGod(*it, true); ++it; }
		}
		for (int idx : godNet) Scripting::SET_PLAYER_INVINCIBLE(idx, true);

		if (!menuOpen) return;

		if (++scanCounter >= 30) { scanCounter = 0; Rescan(); }
		if (entries.empty()) return;

		int total = (int)entries.size();
		if (up)   selected = (selected - 1 + total) % total;
		if (down) selected = (selected + 1) % total;
		if (selected >= total) selected = total - 1;
		if (enter) ToggleEntry(entries[selected]);

		DrawMenu();
	}
}

// se ejecuta despues de iniciar el SDK: aca se agregan hooks y eventos
void plugin::gameStartupEvent()
{
	Log("Plugin cargado (gameStartupEvent)");
	plugin::processScriptsEvent::Add(ProcessGodMenu);
}
