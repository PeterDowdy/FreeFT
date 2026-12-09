// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#pragma once

#include "base.h"
#include <fwk/io/xml.h>
#include <fwk/sys/input.h>

namespace ui {

struct EditorTriggerRule {
	string name;
	bool repeatable = false;
	vector<string> conditions;
	vector<string> actions;
};

class TriggerEditor {
  public:
	TriggerEditor() = default;

	bool isVisible() const { return m_visible; }
	void setVisible(bool visible) { m_visible = visible; }
	void toggleVisible() { m_visible = !m_visible; }

	int addRule(string name = {}, bool repeatable = false);
	bool removeRule(int index);
	bool addCondition(int rule_index, string condition);
	bool removeCondition(int rule_index, int cond_index);
	bool addAction(int rule_index, string action);
	bool removeAction(int rule_index, int action_index);
	bool toggleRepeatable(int rule_index);

	void selectRule(int index);
	int selectedRule() const { return m_selected_rule; }
	const vector<EditorTriggerRule> &rules() const { return m_rules; }
	vector<EditorTriggerRule> &rules() { return m_rules; }
	void clear();

	void loadFromXML(CXmlNode root);
	void loadFromXML(const XmlDocument &doc);
	void saveToXML(XmlNode parent) const;
	void saveToXML(XmlDocument &doc) const;

	bool processInput(const InputState &state, const IRect &viewport);
	void draw(Canvas2D &canvas, const IRect &viewport) const;

  private:
	IRect panelRect(const IRect &viewport) const;

	vector<EditorTriggerRule> m_rules;
	int m_selected_rule = -1;
	int m_cond_preset = 0;
	int m_act_preset = 0;
	bool m_visible = false;
};

}
