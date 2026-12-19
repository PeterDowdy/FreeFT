// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "editor/trigger_editor.h"

#include "ui/window.h"
#include <algorithm>
#include <fwk/gfx/canvas_2d.h>
#include <fwk/gfx/font.h>
#include <map>

namespace ui {

namespace {

constexpr int kPanelWidth = 430;
constexpr int kPanelHeight = 440;
constexpr int kPanelMargin = 12;
constexpr int kHeaderHeight = 26;
constexpr int kToolbarHeight = 26;
constexpr int kRowHeight = 20;
constexpr int kMaxRulesShown = 6;

static const char *s_cond_presets[] = {
	"ZoneEntered(zone_1, player_1)",
	"EnemyCount(faction=1, <= 0)",
	"VarEquals(mission_flag, 1)",
	"TimerExpired(timer_1)",
	"ObjectState(door_1, 1)",
};

static const char *s_act_presets[] = {
	"CompleteObjective(obj_1)",
	"UnlockDoor(door_1)",
	"SpawnWave(spawn_1, 3)",
	"PlaySpeech(npc_1, briefing_1)",
	"SetVar(mission_flag, 1)",
	"EndMission(victory)",
};

bool pointInRect(const int2 &pt, const IRect &r) {
	return pt.x >= r.x() && pt.x < r.ex() && pt.y >= r.y() && pt.y < r.ey();
}

void drawPanelButton(Canvas2D &canvas, const Font &font, const IRect &r, const char *label,
					 bool enabled = true, bool active = false) {
	Color bg = !enabled ? Color(32, 34, 38, 200) :
						  active ? Color(48, 96, 128, 235) : Color(42, 48, 56, 230);
	Color border = enabled ? Color(120, 150, 175, 220) : Color(70, 74, 80, 180);
	Color fg = enabled ? ColorId::white : Color(140, 140, 145, 200);

	canvas.addFilledRect(FRect(r), bg);
	canvas.addRect(FRect(r), border);
	IRect ext = font.evalExtents(label);
	float tx = (float)r.x() + max(4.0f, ((float)r.width() - (float)ext.width()) * 0.5f);
	float ty = (float)r.y() + max(2.0f, ((float)r.height() - (float)ext.height()) * 0.5f);
	res::drawText(font, canvas, float2(tx, ty), {fg, ColorId::black}, label);
}

string formatOpSummary(CXmlNode op_node) {
	string name = string(op_node.tryAttrib("name", ""));
	string p1 = string(op_node.tryAttrib("p1", ""));
	string p2 = string(op_node.tryAttrib("p2", ""));
	string cmp = string(op_node.tryAttrib("op", ""));
	int v = op_node.tryAttrib<int>("v", 0);

	if(name.empty())
		return string(op_node.value());

	string out = name;
	vector<string> parts;
	if(!p1.empty())
		parts.push_back(p1);
	if(!p2.empty())
		parts.push_back(p2);
	if(!cmp.empty())
		parts.push_back(format("% %", cmp, v));
	else if(v != 0)
		parts.push_back(toString(v));

	if(!parts.empty()) {
		out += "(";
		for(size_t i = 0; i < parts.size(); i++) {
			if(i > 0)
				out += ", ";
			out += parts[i];
		}
		out += ")";
	}
	return out;
}

void copyXmlSubtree(CXmlNode src, XmlNode dst) {
	for(const auto &attr : src.allAttribs())
		dst.addAttrib(dst.own(attr.first), dst.own(attr.second));
	ZStr val = src.value();
	if(val && !val.empty())
		dst.setValue(dst.own(val));
	for(CXmlNode child : src.children()) {
		XmlNode dst_child = dst.addChild(dst.own(child.name()));
		copyXmlSubtree(child, dst_child);
	}
}

std::map<const TriggerEditor *, XmlDocument> s_preserved_trigger_scripts;
std::map<const TriggerEditor *, int> s_rule_scroll;

int getRuleScroll(const TriggerEditor *editor, int total_rules) {
	int max_scroll = max(0, total_rules - kMaxRulesShown);
	auto it = s_rule_scroll.find(editor);
	if(it == s_rule_scroll.end())
		return 0;
	return clamp(it->second, 0, max_scroll);
}

void ensureRuleVisible(const TriggerEditor *editor, int selected, int total_rules) {
	int max_scroll = max(0, total_rules - kMaxRulesShown);
	int scroll = getRuleScroll(editor, total_rules);
	if(selected >= 0) {
		if(selected < scroll)
			scroll = selected;
		else if(selected >= scroll + kMaxRulesShown)
			scroll = selected - kMaxRulesShown + 1;
	}
	s_rule_scroll[editor] = clamp(scroll, 0, max_scroll);
}

void preserveTriggerScript(const TriggerEditor *editor, CXmlNode script_node) {
	if(!script_node)
		return;
	XmlDocument saved;
	XmlNode dst = saved.addChild("trigger_script");
	copyXmlSubtree(script_node, dst);
	s_preserved_trigger_scripts[editor] = std::move(saved);
}

}

int TriggerEditor::addRule(string name, bool repeatable) {
	EditorTriggerRule rule;
	rule.name = name.empty() ? format("Rule %", (int)m_rules.size() + 1) : std::move(name);
	rule.repeatable = repeatable;
	m_rules.push_back(std::move(rule));
	m_selected_rule = (int)m_rules.size() - 1;
	ensureRuleVisible(this, m_selected_rule, (int)m_rules.size());
	return m_selected_rule;
}

bool TriggerEditor::removeRule(int index) {
	if(index < 0 || index >= (int)m_rules.size())
		return false;
	m_rules.erase(m_rules.begin() + index);
	if(m_rules.empty())
		m_selected_rule = -1;
	else
		m_selected_rule = clamp(m_selected_rule, 0, (int)m_rules.size() - 1);
	ensureRuleVisible(this, m_selected_rule, (int)m_rules.size());
	return true;
}

bool TriggerEditor::addCondition(int rule_index, string condition) {
	if(rule_index < 0 || rule_index >= (int)m_rules.size() || condition.empty())
		return false;
	m_rules[rule_index].conditions.push_back(std::move(condition));
	return true;
}

bool TriggerEditor::removeCondition(int rule_index, int cond_index) {
	if(rule_index < 0 || rule_index >= (int)m_rules.size())
		return false;
	auto &conds = m_rules[rule_index].conditions;
	if(cond_index < 0 || cond_index >= (int)conds.size())
		return false;
	conds.erase(conds.begin() + cond_index);
	return true;
}

bool TriggerEditor::addAction(int rule_index, string action) {
	if(rule_index < 0 || rule_index >= (int)m_rules.size() || action.empty())
		return false;
	m_rules[rule_index].actions.push_back(std::move(action));
	return true;
}

bool TriggerEditor::removeAction(int rule_index, int action_index) {
	if(rule_index < 0 || rule_index >= (int)m_rules.size())
		return false;
	auto &acts = m_rules[rule_index].actions;
	if(action_index < 0 || action_index >= (int)acts.size())
		return false;
	acts.erase(acts.begin() + action_index);
	return true;
}

bool TriggerEditor::toggleRepeatable(int rule_index) {
	if(rule_index < 0 || rule_index >= (int)m_rules.size())
		return false;
	m_rules[rule_index].repeatable = !m_rules[rule_index].repeatable;
	return true;
}

void TriggerEditor::selectRule(int index) {
	if(m_rules.empty()) {
		m_selected_rule = -1;
		s_rule_scroll.erase(this);
		return;
	}
	m_selected_rule = clamp(index, 0, (int)m_rules.size() - 1);
	ensureRuleVisible(this, m_selected_rule, (int)m_rules.size());
}

void TriggerEditor::clear() {
	m_rules.clear();
	m_selected_rule = -1;
	s_preserved_trigger_scripts.erase(this);
	s_rule_scroll.erase(this);
}

void TriggerEditor::loadFromXML(CXmlNode root) {
	clear();
	if(!root)
		return;

	CXmlNode script =
		(string(root.name()) == "trigger_script") ? root : root.child("trigger_script");
	if(script)
		preserveTriggerScript(this, script);

	CXmlNode mgr = (string(root.name()) == "TriggerManager") ? root : root.child("TriggerManager");
	if(mgr) {
		for(auto rnode = mgr.child("rule"); rnode; rnode = rnode.sibling("rule")) {
			EditorTriggerRule rule;
			rule.name = string(rnode.tryAttrib("name", "Rule"));
			rule.repeatable = (rnode.tryAttrib<int>("repeatable", 0) != 0);
			for(auto cnode = rnode.child("condition"); cnode; cnode = cnode.sibling("condition")) {
				string expr = string(cnode.tryAttrib("expr", ""));
				if(expr.empty())
					expr = string(cnode.value());
				if(!expr.empty())
					rule.conditions.push_back(std::move(expr));
			}
			for(auto anode = rnode.child("action"); anode; anode = anode.sibling("action")) {
				string expr = string(anode.tryAttrib("expr", ""));
				if(expr.empty())
					expr = string(anode.value());
				if(!expr.empty())
					rule.actions.push_back(std::move(expr));
			}
			m_rules.push_back(std::move(rule));
		}
	}

	// Fallback: import legacy <trigger_script> rules if <TriggerManager> was absent
	if(m_rules.empty() && script) {
		for(auto tr = script.child("tr"); tr; tr = tr.sibling("tr")) {
			EditorTriggerRule rule;
			rule.name = string(tr.tryAttrib("name", "Rule"));
			rule.repeatable = (tr.tryAttrib<int>("rep", 0) != 0);
			for(auto op = tr.child("op"); op; op = op.sibling("op")) {
				string kind = string(op.tryAttrib("kind", "act"));
				string summary = formatOpSummary(op);
				if(summary.empty())
					continue;
				if(kind == "cond")
					rule.conditions.push_back(std::move(summary));
				else
					rule.actions.push_back(std::move(summary));
			}
			m_rules.push_back(std::move(rule));
		}
	}

	if(!m_rules.empty())
		m_selected_rule = 0;
}

void TriggerEditor::loadFromXML(const XmlDocument &doc) {
	if(auto mgr = doc.child("TriggerManager"))
		loadFromXML(CXmlNode(mgr));
	else if(auto script = doc.child("trigger_script"))
		loadFromXML(CXmlNode(script));
	else
		clear();

	if(auto script = doc.child("trigger_script"))
		preserveTriggerScript(this, CXmlNode(script));
}

void TriggerEditor::saveToXML(XmlNode parent) const {
	if(!parent)
		return;
	if(!m_rules.empty()) {
		auto mgr = parent.addChild("TriggerManager");
		for(const auto &rule : m_rules) {
			auto rnode = mgr.addChild("rule");
			rnode.addAttrib("name", rnode.own(rule.name));
			rnode.addAttrib("repeatable", rule.repeatable ? 1 : 0);
			for(const auto &cond : rule.conditions) {
				auto cnode = rnode.addChild("condition");
				cnode.addAttrib("expr", cnode.own(cond));
			}
			for(const auto &act : rule.actions) {
				auto anode = rnode.addChild("action");
				anode.addAttrib("expr", anode.own(act));
			}
		}
	}
	if(auto it = s_preserved_trigger_scripts.find(this); it != s_preserved_trigger_scripts.end()) {
		if(auto src = it->second.child("trigger_script")) {
			auto dst = parent.addChild("trigger_script");
			copyXmlSubtree(CXmlNode(src), dst);
		}
	}
}

void TriggerEditor::saveToXML(XmlDocument &doc) const {
	if(!m_rules.empty()) {
		auto mgr = doc.addChild("TriggerManager");
		for(const auto &rule : m_rules) {
			auto rnode = mgr.addChild("rule");
			rnode.addAttrib("name", rnode.own(rule.name));
			rnode.addAttrib("repeatable", rule.repeatable ? 1 : 0);
			for(const auto &cond : rule.conditions) {
				auto cnode = rnode.addChild("condition");
				cnode.addAttrib("expr", cnode.own(cond));
			}
			for(const auto &act : rule.actions) {
				auto anode = rnode.addChild("action");
				anode.addAttrib("expr", anode.own(act));
			}
		}
	}
	if(auto it = s_preserved_trigger_scripts.find(this); it != s_preserved_trigger_scripts.end()) {
		if(auto src = it->second.child("trigger_script")) {
			auto dst = doc.addChild("trigger_script");
			copyXmlSubtree(CXmlNode(src), dst);
		}
	}
}

IRect TriggerEditor::panelRect(const IRect &viewport) const {
	int w = min(kPanelWidth, max(240, viewport.width() - kPanelMargin * 2));
	int h = min(kPanelHeight, max(240, viewport.height() - 60));
	int x1 = viewport.ex() - kPanelMargin;
	int x0 = x1 - w;
	int y0 = viewport.y() + 42;
	return IRect(x0, y0, x1, y0 + h);
}

bool TriggerEditor::processInput(const InputState &state, const IRect &viewport) {
	if(!m_visible)
		return false;

	IRect pr = panelRect(viewport);

	if(state.isKeyDown(InputKey::esc)) {
		m_visible = false;
		return true;
	}
	if(state.isKeyDown(InputKey::up) && !m_rules.empty()) {
		selectRule(max(0, m_selected_rule - 1));
		return true;
	}
	if(state.isKeyDown(InputKey::down) && !m_rules.empty()) {
		selectRule(min((int)m_rules.size() - 1, m_selected_rule + 1));
		return true;
	}
	if(state.isKeyDown(InputKey::pageup) && (int)m_rules.size() > kMaxRulesShown) {
		int max_scroll = (int)m_rules.size() - kMaxRulesShown;
		int scroll = clamp(getRuleScroll(this, (int)m_rules.size()) - kMaxRulesShown, 0, max_scroll);
		s_rule_scroll[this] = scroll;
		if(m_selected_rule >= 0)
			m_selected_rule =
				clamp(m_selected_rule, scroll, min((int)m_rules.size() - 1, scroll + kMaxRulesShown - 1));
		return true;
	}
	if(state.isKeyDown(InputKey::pagedown) && (int)m_rules.size() > kMaxRulesShown) {
		int max_scroll = (int)m_rules.size() - kMaxRulesShown;
		int scroll = clamp(getRuleScroll(this, (int)m_rules.size()) + kMaxRulesShown, 0, max_scroll);
		s_rule_scroll[this] = scroll;
		if(m_selected_rule >= 0)
			m_selected_rule =
				clamp(m_selected_rule, scroll, min((int)m_rules.size() - 1, scroll + kMaxRulesShown - 1));
		return true;
	}
	if(state.isKeyDown('n')) {
		addRule();
		return true;
	}
	if(state.isKeyDown('r') && m_selected_rule >= 0) {
		toggleRepeatable(m_selected_rule);
		return true;
	}
	if(state.isKeyDown('c') && m_selected_rule >= 0) {
		addCondition(m_selected_rule, s_cond_presets[m_cond_preset]);
		m_cond_preset = (m_cond_preset + 1) % arraySize(s_cond_presets);
		return true;
	}
	if(state.isKeyDown('a') && m_selected_rule >= 0) {
		addAction(m_selected_rule, s_act_presets[m_act_preset]);
		m_act_preset = (m_act_preset + 1) % arraySize(s_act_presets);
		return true;
	}

	int2 mp = state.mousePos();
	if(!pointInRect(mp, pr))
		return false;

	if(state.isMouseButtonDown(InputButton::left)) {
		int y = pr.y() + kHeaderHeight + 6;
		int x = pr.x() + 8;
		int bw = 64;
		int gap = 4;

		IRect btn_add(x, y, x + bw, y + kToolbarHeight - 4);
		x += bw + gap;
		IRect btn_del(x, y, x + bw, y + kToolbarHeight - 4);
		x += bw + gap;
		IRect btn_rep(x, y, x + 78, y + kToolbarHeight - 4);
		x += 78 + gap;
		IRect btn_cond(x, y, x + 66, y + kToolbarHeight - 4);
		x += 66 + gap;
		IRect btn_act(x, y, x + 62, y + kToolbarHeight - 4);
		x += 62 + gap;
		IRect btn_close(pr.ex() - 28, pr.y() + 4, pr.ex() - 6, pr.y() + kHeaderHeight - 4);

		if(pointInRect(mp, btn_close)) {
			m_visible = false;
			return true;
		}
		if(pointInRect(mp, btn_add)) {
			addRule();
			return true;
		}
		if(pointInRect(mp, btn_del) && m_selected_rule >= 0) {
			removeRule(m_selected_rule);
			return true;
		}
		if(pointInRect(mp, btn_rep) && m_selected_rule >= 0) {
			toggleRepeatable(m_selected_rule);
			return true;
		}
		if(pointInRect(mp, btn_cond) && m_selected_rule >= 0) {
			addCondition(m_selected_rule, s_cond_presets[m_cond_preset]);
			m_cond_preset = (m_cond_preset + 1) % arraySize(s_cond_presets);
			return true;
		}
		if(pointInRect(mp, btn_act) && m_selected_rule >= 0) {
			addAction(m_selected_rule, s_act_presets[m_act_preset]);
			m_act_preset = (m_act_preset + 1) % arraySize(s_act_presets);
			return true;
		}

		// Rule list rows
		int list_y0 = pr.y() + kHeaderHeight + kToolbarHeight + 12;
		int max_rules_shown = kMaxRulesShown;
		int scroll = getRuleScroll(this, (int)m_rules.size());
		int visible_count = min(max_rules_shown, max(0, (int)m_rules.size() - scroll));
		for(int row = 0; row < visible_count; row++) {
			int idx = scroll + row;
			IRect row_r(pr.x() + 8, list_y0 + row * kRowHeight, pr.ex() - 8,
						list_y0 + (row + 1) * kRowHeight - 2);
			if(pointInRect(mp, row_r)) {
				selectRule(idx);
				return true;
			}
		}

		// Selected rule conditions & actions delete [x] buttons
		if(m_selected_rule >= 0 && m_selected_rule < (int)m_rules.size()) {
			const auto &rule = m_rules[m_selected_rule];
			int detail_y = list_y0 + max_rules_shown * kRowHeight + 10;
			detail_y += 18; // "Conditions:" header
			int max_conds = 4;
			for(int c = 0; c < (int)rule.conditions.size() && c < max_conds; c++) {
				IRect xbtn(pr.ex() - 28, detail_y + c * kRowHeight, pr.ex() - 10,
						   detail_y + (c + 1) * kRowHeight - 2);
				if(pointInRect(mp, xbtn)) {
					removeCondition(m_selected_rule, c);
					return true;
				}
			}
			detail_y += max_conds * kRowHeight + 8 + 18; // "Actions:" header
			int max_acts = 4;
			for(int a = 0; a < (int)rule.actions.size() && a < max_acts; a++) {
				IRect xbtn(pr.ex() - 28, detail_y + a * kRowHeight, pr.ex() - 10,
						   detail_y + (a + 1) * kRowHeight - 2);
				if(pointInRect(mp, xbtn)) {
					removeAction(m_selected_rule, a);
					return true;
				}
			}
		}
	}

	// Consume mouse events over panel
	return true;
}

void TriggerEditor::draw(Canvas2D &canvas, const IRect &viewport) const {
	if(!m_visible)
		return;

	auto &font = res::getFont(WindowStyle::fonts[1]);
	IRect pr = panelRect(viewport);

	canvas.setScissorRect(none);
	canvas.setViewPos(float2(0, 0));

	// Panel background and border
	canvas.addFilledRect(FRect(pr), Color(18, 22, 28, 232));
	canvas.addRect(FRect(pr), Color(90, 145, 195, 240));

	// Title bar
	int scroll = getRuleScroll(this, (int)m_rules.size());
	int visible_count = min(kMaxRulesShown, max(0, (int)m_rules.size() - scroll));
	IRect header(pr.x(), pr.y(), pr.ex(), pr.y() + kHeaderHeight);
	canvas.addFilledRect(FRect(header), Color(30, 48, 68, 245));
	string title = ((int)m_rules.size() > kMaxRulesShown) ?
					   format("TriggerManager Editor [F4]  (%-%/%)", scroll + 1,
							  scroll + visible_count, (int)m_rules.size()) :
					   format("TriggerManager Editor [F4]  (% rules)", (int)m_rules.size());
	res::drawText(font, canvas, float2((float)(pr.x() + 10), (float)(pr.y() + 6)),
			  {ColorId::white, ColorId::black}, title);

	IRect btn_close(pr.ex() - 28, pr.y() + 4, pr.ex() - 6, pr.y() + kHeaderHeight - 4);
	drawPanelButton(canvas, font, btn_close, "X", true, false);

	// Toolbar
	int y = pr.y() + kHeaderHeight + 6;
	int x = pr.x() + 8;
	int bw = 64;
	int gap = 4;
	bool has_sel = (m_selected_rule >= 0 && m_selected_rule < (int)m_rules.size());
	bool is_rep = has_sel && m_rules[m_selected_rule].repeatable;

	drawPanelButton(canvas, font, IRect(x, y, x + bw, y + kToolbarHeight - 4), "+ Rule", true);
	x += bw + gap;
	drawPanelButton(canvas, font, IRect(x, y, x + bw, y + kToolbarHeight - 4), "- Rule", has_sel);
	x += bw + gap;
	drawPanelButton(canvas, font, IRect(x, y, x + 78, y + kToolbarHeight - 4),
					is_rep ? "Rep: ON" : "Rep: OFF", has_sel, is_rep);
	x += 78 + gap;
	drawPanelButton(canvas, font, IRect(x, y, x + 66, y + kToolbarHeight - 4), "+ Cond", has_sel);
	x += 66 + gap;
	drawPanelButton(canvas, font, IRect(x, y, x + 62, y + kToolbarHeight - 4), "+ Act", has_sel);

	// Rule list
	int list_y0 = pr.y() + kHeaderHeight + kToolbarHeight + 12;
	int max_rules_shown = kMaxRulesShown;
	IRect list_box(pr.x() + 6, list_y0 - 2, pr.ex() - 6, list_y0 + max_rules_shown * kRowHeight + 2);
	canvas.addFilledRect(FRect(list_box), Color(12, 14, 18, 210));
	canvas.addRect(FRect(list_box), Color(65, 80, 96, 200));

	if(m_rules.empty()) {
		res::drawText(font, canvas, float2((float)(pr.x() + 14), (float)(list_y0 + 6)),
				  {Color(160, 170, 180), ColorId::black},
				  "No trigger rules. Click [+ Rule] or press N.");
	} else {
		for(int row = 0; row < visible_count; row++) {
			int i = scroll + row;
			const auto &r = m_rules[i];
			IRect row_r(pr.x() + 8, list_y0 + row * kRowHeight, pr.ex() - 8,
						list_y0 + (row + 1) * kRowHeight - 2);
			if(i == m_selected_rule)
				canvas.addFilledRect(FRect(row_r), Color(46, 86, 124, 220));
			string line = format("%: %  [%] (%C / %A)", i + 1, r.name, r.repeatable ? "REP" : "1x",
								 (int)r.conditions.size(), (int)r.actions.size());
			res::drawText(font, canvas, float2((float)(row_r.x() + 6), (float)(row_r.y() + 2)),
					  {i == m_selected_rule ? ColorId::yellow : ColorId::white, ColorId::black},
					  line);
		}
	}

	// Selected rule details
	int detail_y = list_y0 + max_rules_shown * kRowHeight + 10;
	if(has_sel) {
		const auto &rule = m_rules[m_selected_rule];
		res::drawText(font, canvas, float2((float)(pr.x() + 10), (float)detail_y),
				  {Color(130, 210, 255), ColorId::black},
				  format("Conditions (%):", (int)rule.conditions.size()));
		detail_y += 18;
		int max_conds = 4;
		for(int c = 0; c < (int)rule.conditions.size() && c < max_conds; c++) {
			IRect crow(pr.x() + 10, detail_y + c * kRowHeight, pr.ex() - 32,
					   detail_y + (c + 1) * kRowHeight - 2);
			canvas.addFilledRect(FRect(crow), Color(24, 34, 44, 195));
			res::drawText(font, canvas, float2((float)(crow.x() + 6), (float)(crow.y() + 2)),
					  {Color(200, 235, 255), ColorId::black}, rule.conditions[c]);
			IRect xbtn(pr.ex() - 28, detail_y + c * kRowHeight, pr.ex() - 10,
					   detail_y + (c + 1) * kRowHeight - 2);
			drawPanelButton(canvas, font, xbtn, "x", true);
		}
		detail_y += max_conds * kRowHeight + 8;

		res::drawText(font, canvas, float2((float)(pr.x() + 10), (float)detail_y),
				  {Color(150, 255, 170), ColorId::black},
				  format("Actions (%):", (int)rule.actions.size()));
		detail_y += 18;
		int max_acts = 4;
		for(int a = 0; a < (int)rule.actions.size() && a < max_acts; a++) {
			IRect arow(pr.x() + 10, detail_y + a * kRowHeight, pr.ex() - 32,
					   detail_y + (a + 1) * kRowHeight - 2);
			canvas.addFilledRect(FRect(arow), Color(24, 42, 30, 195));
			res::drawText(font, canvas, float2((float)(arow.x() + 6), (float)(arow.y() + 2)),
					  {Color(210, 255, 215), ColorId::black}, rule.actions[a]);
			IRect xbtn(pr.ex() - 28, detail_y + a * kRowHeight, pr.ex() - 10,
					   detail_y + (a + 1) * kRowHeight - 2);
			drawPanelButton(canvas, font, xbtn, "x", true);
		}
	} else {
		res::drawText(font, canvas, float2((float)(pr.x() + 10), (float)detail_y),
				  {Color(150, 160, 170), ColorId::black},
				  "Select a rule to edit conditions & actions.");
	}

	// Footer hint
	res::drawText(font, canvas, float2((float)(pr.x() + 10), (float)(pr.ey() - 18)),
			  {Color(150, 175, 195), ColorId::black},
			  "Keys: [N] New [R] Rep [C] +Cond [A] +Act [PgUp/Dn] [Esc]");
}

}
