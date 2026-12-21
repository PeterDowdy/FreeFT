// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#include "ui/file_dialog.h"
#include "ui/text_box.h"
#include <algorithm>
#include <filesystem>

namespace ui {

static const EnumMap<FileDialogMode, const char *> s_ok_label = {{
	"open",
	"save",
}};

FileDialog::FileDialog(const IRect &rect, const char *title, Mode mode)
	: Window(rect, ColorId::transparent), m_mode(mode) {
	int w = width(), h = height();

	PTextBox title_box = make_shared<TextBox>(IRect(5, 5, w - 5, 25), title);
	title_box->setFont(WindowStyle::fonts[1]);

	m_list_box = make_shared<ListBox>(IRect(5, 25, w - 25, h - 50));
	m_edit_box =
		make_shared<EditBox>(IRect(5, h - 49, w - 5, h - 26), 30, "", WindowStyle::gui_light);
	m_ok_button = make_shared<Button>(IRect(w - 110, h - 25, w - 55, h - 5), s_ok_label[mode], 1);
	PButton cancel_button = make_shared<Button>(IRect(w - 55, h - 25, w - 5, h - 5), "cancel", 0);

	attach(title_box);
	attach(m_ok_button);
	attach(cancel_button);
	attach(m_list_box);
	attach(m_edit_box);

	m_dir_path = "./";
	updateList();
}

void FileDialog::setPath(const FilePath &path) {
	std::error_code ec;
	if(std::filesystem::is_directory(std::filesystem::path(path.c_str()), ec)) {
		m_dir_path = path;
		m_edit_box->setText({});
	} else {
		m_dir_path = path.parent();
		m_edit_box->setText(toUTF32Checked(path.fileName()));
	}
	updateList();
	updateButtons();
}

FilePath FileDialog::path() const { return m_dir_path / toUTF8Checked(m_edit_box->text()); }

void FileDialog::drawContents(Canvas2D &out) const {
	drawWindow(out, IRect({0, 0}, rect().size()), WindowStyle::gui_dark, 3);
}

bool FileDialog::onEvent(const Event &event) {
	if(event.type == Event::escape) {
		close(0);
	} else if(event.type == Event::button_clicked) {
		close(event.value);
	} else if(event.type == Event::element_selected) {
		if(event.value >= 0 && event.value < m_list_box->size()) {
			FilePath file_path = m_dir_path / FilePath((*m_list_box)[event.value].text.c_str());
			file_path = file_path.absolute().get(); // TODO

			std::error_code ec;
			std::filesystem::path fsp(file_path.c_str());
			if(std::filesystem::is_directory(fsp, ec)) {
				m_dir_path = file_path;
				updateList();
			} else if(std::filesystem::is_regular_file(fsp, ec)) {
				m_edit_box->setText(toUTF32Checked(file_path.fileName()));
			}
		}
		updateButtons();
	} else if(event.type == Event::text_modified) {
		auto file_name = toUTF8Checked(m_edit_box->text());
		m_list_box->selectEntry(m_list_box->findEntry(file_name.c_str()));
		updateButtons();
	} else
		return false;

	return true;
}

void FileDialog::updateList() {
	m_list_box->clear();

	namespace fs = std::filesystem;
	std::error_code ec;
	struct Entry {
		string name;
		bool is_dir;
	};
	vector<Entry> entries;
	entries.push_back({"..", true});

	fs::path dir(m_dir_path.c_str());
	if(fs::is_directory(dir, ec)) {
		for(const auto &it : fs::directory_iterator(dir, ec)) {
			if(ec)
				break;
			std::error_code item_ec;
			bool is_dir = fs::is_directory(it.path(), item_ec);
			bool is_reg = !is_dir && fs::is_regular_file(it.path(), item_ec);
			if(!is_dir && !is_reg)
				continue;
			string name = it.path().filename().string();
			if(name.empty() || name[0] == '.')
				continue;
			entries.push_back({std::move(name), is_dir});
		}
	}

	std::sort(entries.begin() + 1, entries.end(), [](const Entry &a, const Entry &b) {
		if(a.is_dir != b.is_dir)
			return a.is_dir > b.is_dir;
		return a.name < b.name;
	});
	for(const auto &e : entries)
		m_list_box->addEntry(e.name.c_str(), e.is_dir ? ColorId::yellow : ColorId::white);
}

void FileDialog::updateButtons() {
	FilePath file_path = m_dir_path / FilePath(toUTF8Checked(m_edit_box->text()));
	std::error_code ec;
	std::filesystem::path fsp(file_path.c_str());

	if(m_mode == FileDialogMode::opening_file)
		m_ok_button->enable(std::filesystem::is_regular_file(fsp, ec));
	else if(m_mode == FileDialogMode::saving_file)
		m_ok_button->enable(!std::filesystem::is_directory(fsp, ec));
}

}
