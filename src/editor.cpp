// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#include "editor/entities_editor.h"
#include "editor/entities_pad.h"
#include "editor/group_editor.h"
#include "editor/group_pad.h"
#include "editor/lighting_editor.h"
#include "editor/tile_selector.h"
#include "editor/tiles_editor.h"
#include "editor/tiles_pad.h"
#include "editor/trigger_editor.h"
#include "editor/view.h"
#include "editor/waypoint_editor.h"

#include "game/entity_map.h"
#include "game/item.h"
#include "game/level.h"
#include "game/tile.h"
#include "game/tile_map.h"
#include "game/trigger.h"
#include "navi_heightmap.h"
#include "navi_map.h"

#include "ui/button.h"
#include "ui/combo_box.h"
#include "ui/file_dialog.h"
#include "ui/progress_bar.h"
#include "ui/text_box.h"
#include "ui/window.h"

#include "res_manager.h"
#include "sys/config.h"

#include "sys/gfx_device.h"

#include <cstdint>
#include <cstring>
#include <deque>
#include <fwk/gfx/canvas_2d.h>
#include <fwk/gfx/font.h>
#include <fwk/sys/on_fail.h>
#include <fwk/vulkan/vulkan_window.h>

#ifdef FWK_PLATFORM_WINDOWS
#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "mpg123.lib")
#pragma comment(lib, "OpenAL32.lib")
#endif

using namespace ui;
using game::EntityMap;
using game::Level;
using game::Sprite;
using game::Tile;
using game::TileMap;

enum EditorMode {
	editing_tiles,
	editing_entities,
	editing_group,

	editing_modes_count,
};

static const char *s_mode_names[editing_modes_count] = {
	"tile map edition",
	"entities edition",
	"tile group edition",
};

static const char *s_save_dialog_names[] = {
	"Saving map",
	"Saving map",
	"Saving tile groups",
};

static const char *s_load_dialog_names[] = {
	"Loading map",
	"Loading map",
	"Loading tile groups",
};

class EditorWindow : public Window {
  public:
	EditorWindow(GfxDevice &gfx_device)
		: Window(IRect(gfx_device.window_ref->size()), ColorId::transparent),
		  m_gfx_device(gfx_device), m_tile_map(m_level.tile_map), m_entity_map(m_level.entity_map) {
		m_maps_path = FilePath(ResManager::instance().dataPath()) / "maps";
		m_left_width = width() / 5;
		int2 res = gfx_device.window_ref->size();

		m_mode = editing_tiles;
		m_tile_map.resize(int2(1024, 1024));
		m_entity_map.resize(int2(1024, 1024));

		loadTileGroup("data/tile_group.xml");
		m_group_editor = make_shared<GroupEditor>(IRect(m_left_width, 0, res.x, res.y));
		m_group_editor->setTarget(&m_group);

		m_mode_box =
			make_shared<ComboBox>(IRect(0, 0, m_left_width * 1 / 2, 22), 0, "Mode: ", s_mode_names);
		m_save_button =
			make_shared<Button>(IRect(m_left_width * 1 / 2, 0, m_left_width * 3 / 4, 22), "Save");
		m_load_button =
			make_shared<Button>(IRect(m_left_width * 3 / 4, 0, m_left_width, 22), "Load");

		m_group_pad =
			make_shared<GroupPad>(IRect(0, 22, m_left_width, res.y), m_group_editor, &m_group);

		m_left_window =
			make_shared<Window>(IRect(0, 0, m_left_width, res.y), WindowStyle::gui_dark);
		m_left_window->attach(m_mode_box);
		m_left_window->attach(m_save_button);
		m_left_window->attach(m_load_button);
		m_left_window->attach(m_group_pad);

		attach(m_left_window);
		attach(m_group_editor);

		//loadMap("data/maps/Assault/Lost Vault_mod.xml");
		loadMap("data/maps/mission02.mod");

		recreateEditors();
	}

	void freeEditors() {
		if(m_tiles_editor) {
			DASSERT(m_left_window);
			m_left_window->detach(m_tiles_pad);
			m_left_window->detach(m_entities_pad);
			detach(m_tiles_editor);
			detach(m_entities_editor);

			m_tiles_editor = nullptr;
			m_entities_editor = nullptr;
			m_tiles_pad = nullptr;
			m_entities_pad = nullptr;
		}
	}

	void recreateEditors(bool reset_view = true) {
		freeEditors();

		IRect rect(m_left_width, 0, width(), height());
		if(reset_view || !m_view)
			m_view.emplace(m_tile_map, m_entity_map, rect.size());
		else
			m_view->updateVisibility();
		m_tiles_editor = make_shared<TilesEditor>(m_tile_map, *m_view.get(), rect);
		m_entities_editor =
			make_shared<EntitiesEditor>(m_tile_map, m_entity_map, *m_view.get(), rect);
		m_tiles_editor->setTileGroup(&m_group);

		m_tiles_pad =
			make_shared<TilesPad>(IRect(0, 22, m_left_width, height()), m_tiles_editor, &m_group);
		m_entities_pad =
			make_shared<EntitiesPad>(IRect(0, 22, m_left_width, height()), m_entities_editor);
		m_entities_pad->setOnBeforeEdit([this]() { pushUndoSnapshot(captureSnapshot()); });
		m_entities_pad->setInspectedEntity(&m_entity_map, m_inspected_entity_id);

		attach(m_tiles_editor);
		attach(m_entities_editor);
		m_left_window->attach(m_tiles_pad);
		m_left_window->attach(m_entities_pad);

		updateVisibility();
	}

	void updateVisibility() {
		m_entities_editor->setVisible(m_mode == editing_entities);
		m_tiles_editor->setVisible(m_mode == editing_tiles);
		m_group_editor->setVisible(m_mode == editing_group);

		m_tiles_pad->setVisible(m_mode == editing_tiles);
		m_entities_pad->setVisible(m_mode == editing_entities);
		m_group_pad->setVisible(m_mode == editing_group);
	}

	uint64_t mapStateHash() const {
		uint64_t h = 14695981039346656037ULL;
		auto mix = [&](uint64_t v) {
			h ^= v;
			h *= 1099511628211ULL;
		};
		auto mixFloat = [&](float f) {
			uint32_t bits = 0;
			memcpy(&bits, &f, sizeof(bits));
			mix(bits);
		};
		for(int i = 0; i < m_tile_map.size(); i++) {
			const auto &obj = m_tile_map[i];
			if(!obj.ptr)
				continue;
			mix((uint64_t)i);
			mix((uint64_t)(uintptr_t)obj.ptr);
			mix((uint64_t)(uint16_t)obj.occluder_id);
			mixFloat(obj.bbox.x());
			mixFloat(obj.bbox.y());
			mixFloat(obj.bbox.z());
			mixFloat(obj.bbox.ex());
			mixFloat(obj.bbox.ey());
			mixFloat(obj.bbox.ez());
		}
		mix(0xDEADBEEFCAFEBABEULL);
		for(int i = 0; i < m_entity_map.size(); i++) {
			const auto &obj = m_entity_map[i];
			if(!obj.ptr)
				continue;
			mix((uint64_t)i);
			mix((uint64_t)(uintptr_t)obj.ptr);
			mixFloat(obj.bbox.x());
			mixFloat(obj.bbox.y());
			mixFloat(obj.bbox.z());
			mixFloat(obj.bbox.ex());
			mixFloat(obj.bbox.ey());
			mixFloat(obj.bbox.ez());
		}
		return h;
	}

	uint64_t authoringStateHash() const {
		uint64_t h = 14695981039346656037ULL;
		auto mix = [&](uint64_t v) {
			h ^= v;
			h *= 1099511628211ULL;
		};
		auto mixFloat = [&](float f) {
			uint32_t bits = 0;
			memcpy(&bits, &f, sizeof(bits));
			mix(bits);
		};
		auto mixStr = [&](const string &s) {
			mix((uint64_t)s.size());
			for(unsigned char ch : s)
				mix(ch);
		};

		mix(0x54524947ULL);
		mix((uint64_t)m_trigger_editor.rules().size());
		for(const auto &r : m_trigger_editor.rules()) {
			mixStr(r.name);
			mix(r.repeatable ? 1ULL : 0ULL);
			mix((uint64_t)r.conditions.size());
			for(const auto &c : r.conditions)
				mixStr(c);
			mix((uint64_t)r.actions.size());
			for(const auto &a : r.actions)
				mixStr(a);
		}

		mix(0x57504E54ULL);
		mix((uint64_t)m_waypoint_editor.chains().size());
		for(const auto &ch : m_waypoint_editor.chains()) {
			mixStr(ch.tag);
			mix(ch.loop ? 1ULL : 0ULL);
			mix((uint64_t)ch.nodes.size());
			for(const auto &p : ch.nodes) {
				mixFloat(p.x);
				mixFloat(p.y);
				mixFloat(p.z);
			}
		}

		mix(0x4C494748ULL);
		mix((uint64_t)m_lighting_editor.lights().size());
		for(const auto &l : m_lighting_editor.lights()) {
			mixFloat(l.pos.x);
			mixFloat(l.pos.y);
			mixFloat(l.pos.z);
			mixFloat(l.color.r);
			mixFloat(l.color.g);
			mixFloat(l.color.b);
			mixFloat(l.color.a);
			mixFloat(l.radius);
		}

		mix(0x414D4249ULL);
		mix((uint64_t)m_lighting_editor.ambients().size());
		for(const auto &a : m_lighting_editor.ambients()) {
			mixFloat(a.pos.x);
			mixFloat(a.pos.y);
			mixFloat(a.pos.z);
			mixFloat(a.radius);
			mixFloat(a.volume);
			mixStr(a.sound);
		}
		return h;
	}

	XmlDocument captureSnapshot() const {
		XmlDocument doc;
		m_tile_map.saveToXML(doc);
		m_entity_map.saveToXML(doc);
		m_trigger_editor.saveToXML(doc);
		if(!m_waypoint_editor.chains().empty())
			m_waypoint_editor.saveToXML(doc);
		if(!m_lighting_editor.lights().empty() || !m_lighting_editor.ambients().empty())
			m_lighting_editor.saveToXML(doc);
		return doc;
	}

	void restoreSnapshot(const XmlDocument &doc) {
		m_pending_snapshot = none;
		m_pending_button = -1;
		EditorMode prev_mode = m_mode;
		auto prev_tiles_mode =
			m_tiles_editor ? m_tiles_editor->mode() : TilesEditor::mode_selecting_normal;
		auto prev_entities_mode =
			m_entities_editor ? m_entities_editor->mode() : EntitiesEditor::Mode::selecting;
		int prev_tile_filter =
			(m_tiles_pad && m_tiles_pad->m_filter_box) ? m_tiles_pad->m_filter_box->selectedId() : 0;
		float prev_dirty_pos =
			(m_tiles_pad && m_tiles_pad->m_dirty_bar) ? m_tiles_pad->m_dirty_bar->pos() : 0.0f;
		const Tile *prev_tile_sel =
			(m_tiles_pad && m_tiles_pad->m_selector) ? m_tiles_pad->m_selector->selection() : nullptr;
		int prev_entity_type_idx = m_entities_pad ? m_entities_pad->selectedEntityTypeIndex() : 0;
		int prev_inspected_id = m_inspected_entity_id;

		auto tile_res = m_tile_map.loadFromXML(doc);
		if(!tile_res)
			tile_res.error().print();
		auto ent_res = m_entity_map.loadFromXML(doc);
		if(!ent_res)
			ent_res.error().print();
		m_trigger_editor.loadFromXML(doc);
		m_waypoint_editor.loadFromXML(doc);
		m_lighting_editor.loadFromXML(doc);

		if(prev_inspected_id < 0 || prev_inspected_id >= m_entity_map.size() ||
		   !m_entity_map[prev_inspected_id].ptr)
			prev_inspected_id = -1;
		m_inspected_entity_id = prev_inspected_id;

		recreateEditors(false);
		m_mode = prev_mode;
		if(m_mode_box)
			m_mode_box->selectEntry((int)m_mode);
		updateVisibility();

		if(m_tiles_editor) {
			m_tiles_editor->setMode(prev_tiles_mode);
			m_tiles_editor->setNewTile(prev_tile_sel);
		}
		if(m_tiles_pad) {
			if(m_tiles_pad->m_filter_box)
				m_tiles_pad->m_filter_box->selectEntry(prev_tile_filter);
			if(m_tiles_pad->m_dirty_bar)
				m_tiles_pad->m_dirty_bar->setPos(prev_dirty_pos);
			if(m_tiles_pad->m_editor_mode_box)
				m_tiles_pad->m_editor_mode_box->selectEntry((int)prev_tiles_mode);
			m_tiles_pad->m_is_grouped_model =
				m_tiles_editor &&
				(m_tiles_editor->isPlacingRandom() || m_tiles_editor->isFilling());
			m_tiles_pad->updateTileList();
			m_tiles_pad->updateDirtyBar();
			if(m_tiles_pad->m_selector && prev_tile_sel)
				m_tiles_pad->m_selector->setSelection(prev_tile_sel);
		}
		if(m_entities_editor)
			m_entities_editor->setMode(prev_entities_mode);
		if(m_entities_pad) {
			m_entities_pad->setEditorModeSelection(prev_entities_mode);
			m_entities_pad->setSelectedEntityTypeIndex(prev_entity_type_idx);
			m_entities_pad->setInspectedEntity(&m_entity_map, m_inspected_entity_id);
		}
	}

	void pushUndoSnapshot(XmlDocument snap) {
		m_undo_stack.push_back(std::move(snap));
		if(m_undo_stack.size() > max_undo_snapshots)
			m_undo_stack.pop_front();
		m_redo_stack.clear();
	}

	void undo() {
		if(m_undo_stack.empty())
			return;
		m_redo_stack.push_back(captureSnapshot());
		if(m_redo_stack.size() > max_undo_snapshots)
			m_redo_stack.pop_front();
		XmlDocument snap = std::move(m_undo_stack.back());
		m_undo_stack.pop_back();
		restoreSnapshot(snap);
		printf("Undo (remaining: %zu)\n", m_undo_stack.size());
	}

	void redo() {
		if(m_redo_stack.empty())
			return;
		m_undo_stack.push_back(captureSnapshot());
		if(m_undo_stack.size() > max_undo_snapshots)
			m_undo_stack.pop_front();
		XmlDocument snap = std::move(m_redo_stack.back());
		m_redo_stack.pop_back();
		restoreSnapshot(snap);
		printf("Redo (remaining: %zu)\n", m_redo_stack.size());
	}

	int pickEntityForInspector(int2 start_screen, int2 end_screen) const {
		if(!m_view)
			return -1;
		int2 view_off = m_view->pos() - int2(m_left_width, 0);
		int2 a = start_screen + view_off;
		int2 b = end_screen + view_off;
		IRect sel(vmin(a, b), vmax(a, b));
		if(sel.width() < 2 && sel.height() < 2)
			sel = sel.enlarge(int2(2, 2));

		vector<int> candidates;
		m_entity_map.findAll(candidates, sel, game::Flags::all | game::Flags::visible);
		for(int idx : candidates) {
			const auto &obj = m_entity_map[idx];
			if(!obj.ptr)
				continue;
			if(obj.ptr->typeId() == game::EntityId::trigger) {
				if(areOverlapping(obj.ptr->currentScreenRect(), sel))
					return idx;
			} else {
				if(sel.width() <= 6 && sel.height() <= 6) {
					if(obj.ptr->testPixel(b))
						return idx;
				} else if(areOverlapping(obj.ptr->currentScreenRect(), sel)) {
					return idx;
				}
			}
		}
		return -1;
	}

	void applyLayerVisibility(bool hide) {
		if(hide) {
			m_hidden_tile_flags.clear();
			m_hidden_entity_flags.clear();

			if(!m_show_floors || !m_show_walls) {
				for(int i = 0; i < m_tile_map.size(); i++) {
					auto &obj = static_cast<Grid &>(m_tile_map)[i];
					if(!obj.ptr)
						continue;
					int obj_flags = obj.flags & Grid::object_flags;
					bool is_floor =
						(obj_flags & (game::Flags::floor_tile | game::Flags::stairs_tile |
									  game::Flags::roof_tile)) != 0;
					bool is_wall =
						(obj_flags & (game::Flags::wall_tile | game::Flags::object_tile)) != 0;
					if((!m_show_floors && is_floor) || (!m_show_walls && is_wall)) {
						m_hidden_tile_flags.emplace_back(i, obj_flags);
						obj.flags &= ~Grid::object_flags;
					}
				}
				if(!m_hidden_tile_flags.empty())
					m_tile_map.updateNodes();
			}

			if(!m_show_entities) {
				for(int i = 0; i < m_entity_map.size(); i++) {
					auto &obj = m_entity_map[i];
					if(!obj.ptr)
						continue;
					int obj_flags = obj.flags & Grid::object_flags;
					m_hidden_entity_flags.emplace_back(i, obj_flags);
					obj.flags &= ~Grid::object_flags;
				}
				if(!m_hidden_entity_flags.empty())
					m_entity_map.updateNodes();
			}
		} else {
			if(!m_hidden_tile_flags.empty()) {
				for(const auto &entry : m_hidden_tile_flags) {
					if(entry.first >= 0 && entry.first < m_tile_map.size()) {
						auto &obj = static_cast<Grid &>(m_tile_map)[entry.first];
						obj.flags = (obj.flags & ~Grid::object_flags) | entry.second;
					}
				}
				m_hidden_tile_flags.clear();
				m_tile_map.updateNodes();
			}
			if(!m_hidden_entity_flags.empty()) {
				for(const auto &entry : m_hidden_entity_flags) {
					if(entry.first >= 0 && entry.first < m_entity_map.size()) {
						auto &obj = m_entity_map[entry.first];
						obj.flags = (obj.flags & ~Grid::object_flags) | entry.second;
					}
				}
				m_hidden_entity_flags.clear();
				m_entity_map.updateNodes();
			}
		}
	}

	void validateMapPlayability() {
		int spawn_count = 0;
		int player_spawn_count = 0;
		int exit_count = 0;
		vector<int3> spawn_centers;
		vector<int3> exit_centers;

		for(int i = 0; i < m_entity_map.size(); i++) {
			const auto &obj = m_entity_map[i];
			if(!obj.ptr)
				continue;
			if(auto *trig = dynamic_cast<const game::Trigger *>(obj.ptr)) {
				int3 center = round(trig->boundingBox().center());
				if(trig->classId() == game::TriggerClassId::spawn_zone) {
					spawn_count++;
					if(trig->factionId() == 0)
						player_spawn_count++;
					spawn_centers.push_back(center);
				} else if(trig->classId() == game::TriggerClassId::exit_zone) {
					exit_count++;
					exit_centers.push_back(center);
				}
			}
		}

		// Build NaviMap from current tile & static entity geometry
		vector<IBox> walkables, blockers;
		walkables.reserve(m_tile_map.size());
		for(int n = 0; n < m_tile_map.size(); n++) {
			const Tile *tile = m_tile_map[n].ptr;
			if(!tile || !game::Flags::test(tile->flags(), game::Flags::all | game::Flags::colliding))
				continue;
			bool is_walkable =
				game::Flags::test(tile->flags(), game::Flags::walkable_tile | game::Flags::wall_tile);
			(is_walkable ? walkables : blockers).push_back((IBox)m_tile_map[n].bbox);
		}
		for(int n = 0; n < m_entity_map.size(); n++) {
			if(m_entity_map[n].ptr &&
			   game::Flags::test(m_entity_map[n].flags,
								 game::Flags::static_entity | game::Flags::colliding))
				blockers.push_back(encloseIntegral(m_entity_map[n].ptr->boundingBox()));
		}

		NaviHeightmap heightmap(m_tile_map.dimensions());
		heightmap.update(walkables, blockers);
		NaviMap navi_map(2);
		navi_map.update(heightmap);
		navi_map.updateReachability();

		int walkable_quads = navi_map.quadCount();
		int walkable_spawns = 0;
		for(const auto &sp : spawn_centers)
			if(navi_map.findQuad(sp) != -1)
				walkable_spawns++;

		int walkable_exits = 0;
		for(const auto &ex : exit_centers)
			if(navi_map.findQuad(ex) != -1)
				walkable_exits++;

		bool path_ok = false;
		if(!spawn_centers.empty() && !exit_centers.empty()) {
			for(const auto &sp : spawn_centers) {
				for(const auto &ex : exit_centers) {
					if(navi_map.isReachable(sp, ex)) {
						path_ok = true;
						break;
					}
				}
				if(path_ok)
					break;
			}
		}

		int issues = 0;
		if(spawn_count == 0)
			issues++;
		if(exit_count == 0)
			issues++;
		if(walkable_quads == 0)
			issues++;
		if(spawn_count > 0 && walkable_spawns == 0)
			issues++;
		if(spawn_count > 0 && exit_count > 0 && !path_ok)
			issues++;

		printf("\n=== Map Playability Validation [F7] ===\n");
		printf("  Spawn zones : %d (player faction 0: %d, on walkable navi: %d/%d) [%s]\n",
			   spawn_count, player_spawn_count, walkable_spawns, spawn_count,
			   (spawn_count > 0 && walkable_spawns > 0) ? "OK" : "WARN");
		printf("  Exit zones  : %d (on walkable navi: %d/%d) [%s]\n", exit_count, walkable_exits,
			   exit_count, (exit_count > 0 && walkable_exits > 0) ? "OK" : "WARN");
		printf("  NaviMap     : %d walkable quads  |  Spawn->Exit reachable: %s\n", walkable_quads,
			   (spawn_count > 0 && exit_count > 0) ? (path_ok ? "YES" : "NO") : "N/A");
		printf("  Authoring   : %zu trigger rules, %zu waypoint chains, %zu lights, %zu ambients\n",
			   m_trigger_editor.rules().size(), m_waypoint_editor.chains().size(),
			   m_lighting_editor.lights().size(), m_lighting_editor.ambients().size());
		printf("  Result      : %s (%d warning%s)\n", issues == 0 ? "PASS" : "ISSUES FOUND", issues,
			   issues == 1 ? "" : "s");
		printf("=======================================\n");
		fflush(stdout);

		m_validation_banner = format(
			"Validate [F7]: % | Spawns:%(%) Exits:%(%) Navi:% quads Path:%",
			issues == 0 ? "PASS" : format("% WARN", issues), spawn_count, walkable_spawns,
			exit_count, walkable_exits, walkable_quads,
			(spawn_count > 0 && exit_count > 0) ? (path_ok ? "OK" : "BLOCKED") : "N/A");
		m_validation_banner_until = getTime() + 6.0;
	}

	void drawLayerOverlay(Canvas2D &canvas) const {
		if(m_mode != editing_tiles && m_mode != editing_entities)
			return;
		IRect viewport_rect(m_left_width, 0, width(), height());
		if(m_view) {
			m_waypoint_editor.drawViewport(canvas, m_view->pos(), viewport_rect);
			m_lighting_editor.drawViewport(canvas, m_view->pos(), viewport_rect);
		}

		auto &font = res::getFont(WindowStyle::fonts[1]);
		string text = format(
			"[F1] Flr:% | [F2] Wall:% | [F3] Ent:% | [F4] Trig | [F5] WP | [F6] Light | [F7] Check",
			m_show_floors ? "ON" : "OFF", m_show_walls ? "ON" : "OFF",
			m_show_entities ? "ON" : "OFF");
		IRect ext = font.evalExtents(text);
		int pad = 6;
		int x1 = width() - 8;
		int x0 = max(m_left_width + 8, x1 - ext.width() - pad * 2);
		int y0 = 8;
		int y1 = y0 + ext.height() + pad * 2;
		canvas.setScissorRect(none);
		canvas.setViewPos(float2(0, 0));
		canvas.addFilledRect(FRect((float)x0, (float)y0, (float)x1, (float)y1),
							 Color(16, 16, 20, 190));
		canvas.addRect(FRect((float)x0, (float)y0, (float)x1, (float)y1),
					   Color(120, 140, 120, 220));
		res::drawText(font, canvas, float2((float)(x0 + pad), (float)(y0 + pad)),
				  {ColorId::white, ColorId::black}, text);

		m_trigger_editor.draw(canvas, viewport_rect);
		m_waypoint_editor.drawPanel(canvas, viewport_rect);
		m_lighting_editor.drawPanel(canvas, viewport_rect);

		if(!m_validation_banner.empty() && getTime() < m_validation_banner_until) {
			IRect bext = font.evalExtents(m_validation_banner);
			int bx0 = m_left_width + 12;
			int by1 = height() - 12;
			int by0 = by1 - bext.height() - pad * 2;
			int bx1 = min(width() - 12, bx0 + bext.width() + pad * 2);
			canvas.addFilledRect(FRect((float)bx0, (float)by0, (float)bx1, (float)by1),
								 Color(18, 28, 22, 225));
			canvas.addRect(FRect((float)bx0, (float)by0, (float)bx1, (float)by1),
						   Color(110, 220, 140, 235));
			res::drawText(font, canvas, float2((float)(bx0 + pad), (float)(by0 + pad)),
					  {Color(220, 255, 220), ColorId::black}, m_validation_banner);
		}
	}

	void process(const InputState &state) override {
		if(!m_file_dialog) {
			if(state.isKeyDown(InputKey::f1))
				m_show_floors = !m_show_floors;
			if(state.isKeyDown(InputKey::f2))
				m_show_walls = !m_show_walls;
			if(state.isKeyDown(InputKey::f3))
				m_show_entities = !m_show_entities;
			if(state.isKeyDown(InputKey::f4)) {
				m_trigger_editor.toggleVisible();
				if(m_trigger_editor.isVisible()) {
					m_waypoint_editor.setVisible(false);
					m_lighting_editor.setVisible(false);
				}
			}
			if(state.isKeyDown(InputKey::f5)) {
				m_waypoint_editor.toggleVisible();
				if(m_waypoint_editor.isVisible()) {
					m_trigger_editor.setVisible(false);
					m_lighting_editor.setVisible(false);
				}
			}
			if(state.isKeyDown(InputKey::f6)) {
				m_lighting_editor.toggleVisible();
				if(m_lighting_editor.isVisible()) {
					m_trigger_editor.setVisible(false);
					m_waypoint_editor.setVisible(false);
				}
			}
			if(state.isKeyDown(InputKey::f7))
				validateMapPlayability();
		}
		if(!m_file_dialog && (m_mode == editing_tiles || m_mode == editing_entities)) {
			bool ctrl =
				state.isKeyPressed(InputKey::lctrl) || state.isKeyPressed(InputKey::rctrl);
			if(ctrl && state.isKeyDown('z')) {
				undo();
				return;
			}
			if(ctrl && state.isKeyDown('y')) {
				redo();
				return;
			}

			IRect viewport_rect(m_left_width, 0, width(), height());
			bool any_overlay_visible = m_trigger_editor.isVisible() ||
									   m_waypoint_editor.isVisible() ||
									   m_lighting_editor.isVisible();
			bool may_edit_overlay =
				any_overlay_visible &&
				(state.isMouseButtonDown(InputButton::left) ||
				 state.isMouseButtonDown(InputButton::right) ||
				 state.isKeyDown(InputKey::del) || state.isKeyDown('n') ||
				 state.isKeyDown('r') || state.isKeyDown('c') || state.isKeyDown('a') ||
				 state.isKeyDown('l'));
			uint64_t overlay_pre_hash = may_edit_overlay ? authoringStateHash() : 0;
			Maybe<XmlDocument> overlay_pre_snap;
			if(may_edit_overlay)
				overlay_pre_snap = captureSnapshot();

			bool overlay_consumed = false;
			if(m_trigger_editor.processInput(state, viewport_rect))
				overlay_consumed = true;
			else if(m_view && m_waypoint_editor.processInput(state, m_view->pos(),
															 m_view->gridHeight(), viewport_rect))
				overlay_consumed = true;
			else if(m_view && m_lighting_editor.processInput(state, m_view->pos(),
															 m_view->gridHeight(), viewport_rect))
				overlay_consumed = true;

			if(overlay_consumed) {
				if(overlay_pre_snap && authoringStateHash() != overlay_pre_hash)
					pushUndoSnapshot(std::move(*overlay_pre_snap));
				return;
			}

			if(m_mode == editing_entities && m_entities_pad && !ctrl) {
				if(state.isKeyDown('['))
					m_entities_pad->adjustInspectedFaction(-1);
				else if(state.isKeyDown(']'))
					m_entities_pad->adjustInspectedFaction(1);
			}

			bool over_canvas = state.mousePos().x >= m_left_width;
			bool in_selecting_mode =
				(m_mode == editing_tiles && m_tiles_editor && m_tiles_editor->isSelecting()) ||
				(m_mode == editing_entities && m_entities_editor &&
				 m_entities_editor->mode() == EntitiesEditor::Mode::selecting);
			bool in_placing_mode =
				(m_mode == editing_tiles && m_tiles_editor && !m_tiles_editor->isSelecting()) ||
				(m_mode == editing_entities && m_entities_editor &&
				 m_entities_editor->mode() == EntitiesEditor::Mode::placing);

			if(m_mode == editing_entities && in_selecting_mode) {
				if(over_canvas && !ctrl && state.isMouseButtonDown(InputButton::left)) {
					m_entity_pick_active = true;
					m_entity_pick_start = state.mousePos();
				} else if(m_entity_pick_active && !state.isMouseButtonPressed(InputButton::left)) {
					m_entity_pick_active = false;
					m_inspected_entity_id =
						pickEntityForInspector(m_entity_pick_start, state.mousePos());
					if(m_entities_pad)
						m_entities_pad->setInspectedEntity(&m_entity_map, m_inspected_entity_id);
				}
			} else {
				m_entity_pick_active = false;
			}

			bool immediate_edit = false;
			if(state.isKeyDown(InputKey::del)) {
				immediate_edit = true;
			} else if(over_canvas && !ctrl && state.isMouseButtonDown(InputButton::left) &&
					  m_mode == editing_tiles && m_tiles_editor &&
					  m_tiles_editor->isChangingOccluders()) {
				immediate_edit = true;
			}

			Maybe<XmlDocument> immediate_snap;
			uint64_t immediate_hash = 0;
			if(immediate_edit) {
				immediate_hash = mapStateHash();
				immediate_snap = captureSnapshot();
			} else if(over_canvas && !ctrl && state.isMouseButtonDown(InputButton::left) &&
					  in_placing_mode) {
				m_pending_hash = mapStateHash();
				m_pending_snapshot = captureSnapshot();
				m_pending_button = 0;
			} else if(over_canvas && !state.isMouseButtonPressed(InputButton::left) &&
					  state.isMouseButtonDown(InputButton::right) && in_selecting_mode) {
				m_pending_hash = mapStateHash();
				m_pending_snapshot = captureSnapshot();
				m_pending_button = 1;
			}

			Window::process(state);

			if(state.isKeyDown(InputKey::del) && m_entities_pad)
				m_entities_pad->setInspectedEntity(&m_entity_map, m_inspected_entity_id);

			if(immediate_snap && mapStateHash() != immediate_hash)
				pushUndoSnapshot(std::move(*immediate_snap));

			if(m_pending_snapshot) {
				bool released =
					(m_pending_button == 0 && !state.isMouseButtonPressed(InputButton::left)) ||
					(m_pending_button == 1 && !state.isMouseButtonPressed(InputButton::right));
				if(released) {
					if(mapStateHash() != m_pending_hash)
						pushUndoSnapshot(std::move(*m_pending_snapshot));
					m_pending_snapshot = none;
					m_pending_button = -1;
				}
			}
			return;
		}
		Window::process(state);
	}

	virtual bool onEvent(const Event &ev) {
		if(ev.source == m_tiles_editor.get())
			m_tiles_pad->onEvent(ev);
		else if(ev.source == m_entities_editor.get())
			m_entities_pad->onEvent(ev);
		else if(ev.type == Event::element_selected && m_mode_box.get() == ev.source) {
			m_mode = (EditorMode)(ev.value);
			updateVisibility();
		} else if(ev.type == Event::button_clicked && m_load_button.get() == ev.source) {
			IRect dialog_rect = IRect(-200, -150, 200, 150) + center();
			m_file_dialog = make_shared<FileDialog>(dialog_rect, s_load_dialog_names[m_mode],
													FileDialogMode::opening_file);
			m_file_dialog->setPath("data/");
			attach(m_file_dialog, true);
		} else if(ev.type == Event::button_clicked && m_save_button.get() == ev.source) {
			IRect dialog_rect = IRect(-200, -150, 200, 150) + center();
			m_file_dialog = make_shared<FileDialog>(dialog_rect, s_save_dialog_names[m_mode],
													FileDialogMode::saving_file);
			m_file_dialog->setPath("data/");
			attach(m_file_dialog, true);
		} else if(ev.type == Event::window_closed && m_file_dialog.get() == ev.source) {
			if(ev.value && m_file_dialog->mode() == FileDialogMode::saving_file) {
				if(m_mode == editing_tiles || m_mode == editing_entities)
					saveMap(m_file_dialog->path().c_str());
				else
					saveTileGroup(m_file_dialog->path().c_str());
			} else if(ev.value && m_file_dialog->mode() == FileDialogMode::opening_file) {
				if(m_mode == editing_tiles || m_mode == editing_entities)
					loadMap(m_file_dialog->path().c_str());
				else
					loadTileGroup(m_file_dialog->path().c_str());
			}

			m_file_dialog = nullptr;
		} else
			return false;

		return true;
	}

	string mapName(FilePath path) const {
		if(path.isRelative())
			path = path.absolute().get();
		return FilePath(path).relative(m_maps_path);
	}

	void loadMap(Str file_name) {
		print("Loading Map: % ", file_name);
		fflush(stdout);
		double time = getTime();

		if(access(file_name)) {
			auto result = m_level.load(mapName(file_name));
			if(!result)
				result.error().print();
			m_undo_stack.clear();
			m_redo_stack.clear();
			m_pending_snapshot = none;
			m_pending_button = -1;
			m_inspected_entity_id = -1;
			m_trigger_editor.clear();
			m_waypoint_editor.clear();
			m_lighting_editor.clear();
			if(!file_name.endsWith(".mod")) {
				string xml_path(file_name);
				if(auto ex_doc = XmlDocument::load(xml_path)) {
					m_trigger_editor.loadFromXML(*ex_doc);
					m_waypoint_editor.loadFromXML(*ex_doc);
					m_lighting_editor.loadFromXML(*ex_doc);
				}
			}
			recreateEditors();
		}
		printf("(%.2f sec)\n", getTime() - time);
	}

	void loadTileGroup(const char *file_name) {
		printf("Loading TileGroup: %s\n", file_name);
		if(access(file_name)) {
			auto doc = std::move(XmlDocument::load(file_name).get()); //TODO
			m_group.loadFromXML(doc);
		}
	}

	void saveMap(Str file_name) const {
		print("Saving Map: % ", file_name);
		fflush(stdout);
		double time = getTime();
		XmlDocument doc;
		m_tile_map.saveToXML(doc);
		m_entity_map.saveToXML(doc);
		m_trigger_editor.saveToXML(doc);
		if(!m_waypoint_editor.chains().empty())
			m_waypoint_editor.saveToXML(doc);
		if(!m_lighting_editor.lights().empty() || !m_lighting_editor.ambients().empty())
			m_lighting_editor.saveToXML(doc);
		auto result = doc.save(format("data/maps/%", mapName(file_name)));
		if(!result)
			result.error().print();
		printf(" (%.2f sec)\n", getTime() - time);
		//TODO: nie ma warninga ze nie udalo sie zapisac
	}

	void saveTileGroup(const char *file_name) const {
		printf("Saving TileGroup: %s\n", file_name);
		XmlDocument doc;
		m_group.saveToXML(doc);
		doc.save(file_name).check();
		//TODO: nie ma warninga ze nie udalo sie zapisac
	}

	bool mainLoop() {
		Tile::setFrameCounter((int)((getTime() - m_start_time) * 15.0));
		TextureCache::instance().nextFrame().check();

		process(m_gfx_device.window_ref->inputState());
		int2 window_size = m_gfx_device.window_ref->size();
		Canvas2D canvas(IRect(window_size), Orient2D::y_down);
		applyLayerVisibility(true);
		draw(canvas);
		applyLayerVisibility(false);
		drawLayerOverlay(canvas);
		m_gfx_device.drawFrame(canvas).check();
		TextureCache::instance().nextFrame().check();

		return true;
	}

	static bool mainLoop(VulkanWindow &window, void *pthis) {
		return ((EditorWindow *)pthis)->mainLoop();
	}

	GfxDevice &m_gfx_device;
	EditorMode m_mode;

	Level m_level;
	TileMap &m_tile_map;
	EntityMap &m_entity_map;
	TileGroup m_group;

	PComboBox m_mode_box;
	PButton m_save_button;
	PButton m_load_button;
	PFileDialog m_file_dialog;

	PWindow m_left_window;
	PGroupPad m_group_pad;
	PTilesPad m_tiles_pad;
	PEntitiesPad m_entities_pad;

	PView m_view;
	PTilesEditor m_tiles_editor;
	PEntitiesEditor m_entities_editor;
	PGroupEditor m_group_editor;

	int m_left_width;
	FilePath m_maps_path;
	double m_start_time = getTime();

	static constexpr size_t max_undo_snapshots = 10;
	std::deque<XmlDocument> m_undo_stack;
	std::deque<XmlDocument> m_redo_stack;
	Maybe<XmlDocument> m_pending_snapshot;
	uint64_t m_pending_hash = 0;
	int m_pending_button = -1;

	bool m_show_floors = true;
	bool m_show_walls = true;
	bool m_show_entities = true;
	vector<pair<int, int>> m_hidden_tile_flags;
	vector<pair<int, int>> m_hidden_entity_flags;

	int m_inspected_entity_id = -1;
	bool m_entity_pick_active = false;
	int2 m_entity_pick_start = int2(0, 0);

	TriggerEditor m_trigger_editor;
	WaypointEditor m_waypoint_editor;
	LightingEditor m_lighting_editor;
	string m_validation_banner;
	double m_validation_banner_until = 0.0;
};

void preloadTiles() {
	printf("Enumerating tiles\n");
	auto file_names = findFiles("data/tiles/", FindFileOpt::regular_file | FindFileOpt::recursive);

	printf("Preloading tiles");
	auto [prefix, suffix] = ResManager::instance().prefixSuffix(ResType::tile);
	auto current_path = FilePath::current().get(); // TODO
	FilePath tiles_path = FilePath(prefix).absolute(current_path);

	for(int n = 0; n < file_names.size(); n++) {
		ON_FAIL("\nError while loading file: %", file_names[n].path);

		if(n * 100 / file_names.size() > (n - 1) * 100 / file_names.size()) {
			printf(".");
			fflush(stdout);
		}

		FilePath tile_path = file_names[n].path.absolute(current_path).relative(tiles_path);
		string tile_name = tile_path;
		if(removeSuffix(tile_name, suffix))
			ResManager::instance().getTile(tile_name);
	}
	printf("\n");
}

Ex<int> exMain() {
	Config config("editor");

	auto gfx_device = EX_PASS(GfxDevice::create("editor", config));

	ResManager res_mgr(gfx_device.device_ref);
	TextureCache tex_cache(*gfx_device.device_ref);
	preloadTiles();
	game::loadData(true);

	EditorWindow window(gfx_device);
	gfx_device.window_ref->runMainLoop(&EditorWindow::mainLoop, &window);

	return 0;
}

int main(int argc, char **argv) {
	auto result = exMain();
	if(!result) {
		result.error().print();
		return 1;
	}
	return *result;
}
