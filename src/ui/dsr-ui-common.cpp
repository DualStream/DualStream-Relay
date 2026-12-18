/*
DualStream Relay for OBS
Copyright (C) 2026 Dual Stream Studio Inc <hello@dualstream.gg>

SPDX-License-Identifier: GPL-2.0-or-later

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License along
with this program. If not, see <https://www.gnu.org/licenses/>
*/

#include "dsr-ui-common.hpp"

#include <QFile>
#include <QFrame>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QPushButton>
#include <QSaveFile>
#include <QStyle>
#include <QVBoxLayout>
#include <QWidget>

#include <obs-module.h>
#include <util/platform.h>

namespace {

QString settingsFilePath()
{
	char *path = obs_module_config_path("settings.json");
	if (!path)
		return QString();
	QString result = QString::fromUtf8(path);
	bfree(path);
	return result;
}

} // namespace

QString dsrText(const char *key)
{
	return QString::fromUtf8(obs_module_text(key));
}

QString dsrCanvasDisplay(const QString &canvas)
{
	if (canvas == QLatin1String("portrait"))
		return dsrText("Canvas.Portrait");
	if (canvas == QLatin1String("both"))
		return dsrText("Canvas.Both");
	return dsrText("Canvas.Landscape");
}

namespace {
/* The codes with plain words, and whether each is about a stream that is
 * running rather than a refusal. */
struct DestErrorWords {
	const char *code;
	bool running;
};
const DestErrorWords kDestErrorWords[] = {
	/* About a stream that is running. */
	{"PASSTHROUGH_UNFIT", true},
	{"LADDER_NOT_HONOURED", true},
	{"PLAN_NOT_HONOURED", true},
	{"INGEST_UNREADABLE", true},
	{"PLATFORM_GOLIVE_FAILED", true},
	{"YT_LATENCY_CAPS_1080P", true},
	{"YT_DUAL_FALLBACK", true},
	{"YT_VERTICAL_FEED_MISSING", true},
	{"YT_VERTICAL_FEED_TIMEOUT", true},
	/* Why a destination was refused. */
	{"PLAN_NO_RENDITION", false},
	{"TWITCH_NEEDS_H264", false},
	{"NO_ACCOUNT", false},
	{"ACCOUNT_INACTIVE", false},
	{"PLATFORM_MISMATCH", false},
	{"UNKNOWN_PLATFORM", false},
	{"TOKEN_EXPIRED", false},
	{"RESOLVE_ERROR", false},
	{"MISSING_CUSTOM_RTMP", false},
	{"EMPTY_KEY", false},
	{"BAD_SCHEME", false},
	{"BAD_URL", false},
	{"PRIVATE_HOST", false},
	{"TWITCH_KEY_FAILED", false},
	{"TWITCH_NO_KEY", false},
	{"KICK_KEY_FAILED", false},
	{"KICK_NO_KEY", false},
	{"KICK_BAD_URL", false},
	{"YT_API_FAILED", false},
	{"YT_NO_STREAM", false},
	{"YT_NO_BROADCAST", false},
	{"YT_QUOTA_EXHAUSTED", false},
	{"X_TOKEN_STALE", false},
	{"X_INVALID", false},
	{"X_CREDITS_DEPLETED", false},
	{"X_SCOPES", false},
	{"X_NOT_ELIGIBLE", false},
	{"X_SOURCE_BUSY", false},
	{"X_SOURCE_NOT_ACTIVE", false},
	{"X_RATE_LIMITED", false},
	{"X_UPSTREAM", false},
	{"X_BAD_URL", false},
	{"X_NO_KEY", false},
	{"X_NO_SOURCE", false},
	{"X_LANDSCAPE_ONLY", false},
	/* Why a destination the relay keeps retrying is not live. */
	{"FACEBOOK_LIVE_ENDED", false},
};
} // namespace

QString dsrDestErrorText(const QString &code)
{
	for (const DestErrorWords &known : kDestErrorWords) {
		if (code == QLatin1String(known.code)) {
			const QByteArray key = QByteArray("DestError.") + known.code;
			return dsrText(key.constData());
		}
	}
	return QString();
}

bool dsrDestErrorAboutRunning(const QString &code)
{
	for (const DestErrorWords &known : kDestErrorWords) {
		if (code == QLatin1String(known.code))
			return known.running;
	}
	return false;
}

QString dsrDestRefusalText(const QString &code)
{
	if (code.isEmpty() || dsrDestErrorAboutRunning(code))
		return QString();
	const QString words = dsrDestErrorText(code);
	return words.isEmpty() ? dsrText("DestError.Fallback").arg(code) : words;
}

QFrame *dsrMakeSeparator()
{
	QFrame *line = new QFrame;
	line->setFrameShape(QFrame::HLine);
	line->setFrameShadow(QFrame::Sunken);
	return line;
}

QLabel *dsrMakeSectionHeader(const char *key)
{
	QLabel *label = new QLabel(dsrText(key));
	label->setStyleSheet(QStringLiteral("font-weight: 600;"));
	return label;
}

QLabel *dsrMakeNote(const QString &text)
{
	QLabel *note = new QLabel(text);
	note->setObjectName(QStringLiteral("settingsNote"));
	note->setWordWrap(true);
	return note;
}

bool dsrInStreamSuite()
{
	return obs_get_module("aitum-stream-suite") != nullptr;
}

QString dsrBrandTitle()
{
	return dsrText(dsrInStreamSuite() ? "Brand.WindowAitum" : "Brand.Window");
}

QWidget *dsrMakeBrandHeader()
{
	QWidget *header = new QWidget;
	QVBoxLayout *layout = new QVBoxLayout(header);
	layout->setContentsMargins(0, 0, 0, 0);
	layout->setSpacing(2);
	QLabel *name = new QLabel(dsrText(dsrInStreamSuite() ? "Brand.NameAitum" : "Brand.Name"));
	name->setObjectName(QStringLiteral("brandName"));
	layout->addWidget(name);
	if (dsrInStreamSuite()) {
		QLabel *by = new QLabel(dsrText("Brand.PoweredBy"));
		by->setObjectName(QStringLiteral("brandBy"));
		layout->addWidget(by);
	}
	return header;
}

QPushButton *dsrMakeLinkButton(const QString &text)
{
	QPushButton *link = new QPushButton(text);
	link->setObjectName(QStringLiteral("linkButton"));
	link->setCursor(Qt::PointingHandCursor);
	link->setFlat(true);
	/* Enter belongs to the window's main button, never to a link. */
	link->setAutoDefault(false);
	return link;
}

void dsrRepolish(QWidget *widget)
{
	widget->style()->unpolish(widget);
	widget->style()->polish(widget);
}

bool dsrReadFlag(const char *key)
{
	QFile file(settingsFilePath());
	if (!file.open(QIODevice::ReadOnly))
		return false;
	return QJsonDocument::fromJson(file.readAll()).object().value(QString::fromUtf8(key)).toBool();
}

void dsrWriteFlag(const char *key, bool value)
{
	char *dir = obs_module_config_path("");
	if (dir) {
		os_mkdirs(dir);
		bfree(dir);
	}

	QJsonObject obj;
	QFile existing(settingsFilePath());
	if (existing.open(QIODevice::ReadOnly)) {
		obj = QJsonDocument::fromJson(existing.readAll()).object();
		existing.close();
	}
	obj.insert(QString::fromUtf8(key), value);

	QSaveFile file(settingsFilePath());
	if (!file.open(QIODevice::WriteOnly))
		return;
	file.write(QJsonDocument(obj).toJson(QJsonDocument::Compact));
	file.commit();
}

QString dsrSharedStyleSheet()
{
	QString sheet = QStringLiteral(R"(
#mutedText { color: palette(text); font-size: 12px; }
#bodyText { font-size: 13px; }

/* Secondary text: a fixed grey rather than a palette color, because it has to
 * stay quieter than body text on light and dark OBS themes alike. */
#settingsNote { color: #8A8A8A; font-size: 11px; }
#settingsValue { font-size: 12px; }
#monoValue { font-family: monospace; font-size: 11px; color: #8A8A8A; }

/* State of the thing named beside it: the dock's header, a routing state. */
#statusPill {
	border-radius: 11px;
	padding: 3px 12px;
	font-weight: 600;
	font-size: 12px;
	color: palette(text);
	background: rgba(128, 128, 128, 38);
}
#statusPill[state="live"]      { color: #F75B1E; background: rgba(247, 91, 30, 40); }
#statusPill[state="onair"]     { color: #4ADE80; background: rgba(74, 222, 128, 38); }
#statusPill[state="ready"]     { color: #33A9D1; background: rgba(8, 142, 188, 40); }
#statusPill[state="protected"] { color: #33A9D1; background: rgba(8, 142, 188, 40); }
#statusPill[state="warn"]      { color: #E8981C; background: rgba(245, 158, 11, 38); }
#statusPill[state="error"]     { color: #F87171; background: rgba(239, 68, 68, 38); }

/* Destructive action, wherever one is offered. */
#endButton {
	background: rgba(239, 68, 68, 26);
	color: #F87171;
	border: none;
	border-radius: 8px;
	padding: 7px 14px;
	font-weight: 500;
	font-size: 12px;
}
#endButton:hover   { background: rgba(239, 68, 68, 48); }
#endButton:pressed { background: rgba(239, 68, 68, 66); }

/* One rounded surface per topic in a settings dialog. */
#settingsCard {
	border-radius: 10px;
	background: rgba(255, 255, 255, 10);
}

/* The cards scroll over the dialog's own background. */
#settingsScroll, #settingsScroll > QWidget, #settingsContent {
	background: transparent;
}

/* One row shape for anything that names a platform: the destination rows in
 * the dock and the connected-account rows in the add dialog. */
#destRow, #accountRow {
	border-radius: 10px;
	background: rgba(255, 255, 255, 10);
}
#accountRow[added="true"] { background: rgba(255, 255, 255, 6); }

/* Stream Suite's theme spaces labels, buttons and lists apart with a margin
 * of their own. Inside a row that margin crops the platform mark and pushes
 * the row's controls off center. */
#platformMark,
#destRow QLabel, #destRow QPushButton, #destRow QComboBox,
#accountRow QLabel, #accountRow QPushButton, #accountRow QComboBox { margin: 0; }
#accountRow QPushButton, #accountRow QComboBox { padding-top: 0; padding-bottom: 0; }
#destName { font-weight: 500; }
#canvasBadge {
	color: palette(text);
	font-size: 11px;
	padding: 1px 7px;
	border-radius: 8px;
	background: rgba(128, 128, 128, 40);
}

/* The product's name and the form under it in the sign-in and account
 * windows. */
#brandName { font-size: 20px; font-weight: 700; }
#brandBy { color: #8A8A8A; font-size: 12px; }
#formHeading { font-size: 15px; font-weight: 600; }
#fieldLabel { font-size: 12px; font-weight: 500; }
#formError { color: #F87171; font-size: 12px; }

/* Text that acts as a link. The theme's button box is taken off. */
QPushButton#linkButton {
	background: transparent;
	border: none;
	padding: 0;
	margin: 0;
	min-height: 0;
	color: #F3490E;
	font-size: 12px;
}
QPushButton#linkButton:hover { text-decoration: underline; }
QPushButton#linkButton:disabled { color: #8A8A8A; }

#primaryButton {
	background-color: #F3490E;
	color: #FFFFFF;
	border: none;
	border-radius: 8px;
	padding: 8px 16px;
	font-weight: 500;
	font-size: 13px;
}
#primaryButton:hover   { background-color: #FF5A1F; }
#primaryButton:pressed { background-color: #D63F0C; }
#primaryButton:disabled { background-color: rgba(243, 73, 14, 80); color: rgba(255, 255, 255, 120); }

QScrollArea { background: transparent; }
QScrollArea > QWidget > QWidget { background: transparent; }
QScrollBar:vertical { background: transparent; width: 8px; margin: 0; }
QScrollBar::handle:vertical { background: rgba(128, 128, 128, 90); border-radius: 4px; min-height: 24px; }
QScrollBar::handle:vertical:hover { background: rgba(128, 128, 128, 130); }
QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }
QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background: transparent; }
)");
	/* Stream Suite fills only the cards of its Outputs panel, one of which
	 * is each relay destination. The destination rows here take that same
	 * fill and the rest sit flat on the window. */
	if (dsrInStreamSuite())
		sheet += QStringLiteral(
			"#settingsCard, #accountRow, #accountRow[added=\"true\"] { background: transparent; }\n"
			"#destRow { background: rgba(127, 127, 127, 20); border-radius: 6px; }\n");
	return sheet;
}
