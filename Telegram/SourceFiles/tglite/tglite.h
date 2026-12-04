/*
Plume — свои функции поверх Telegram Desktop: встроенный VPN по подписке StealthSurf
(xray рядом с программой + обычный прокси Telegram) и обновления со своего сервера.
Licensed under GNU GPL v. 3.
*/
#pragma once

#include "base/unixtime.h"

#include <QtCore/QJsonObject>
#include <rpl/producer.h>

class History;
class HistoryItem;
class PeerData;
class QWidget;

namespace Ui {
class PopupMenu;
class RpWidget;
} // namespace Ui

namespace Main {
class Account;
class Session;
} // namespace Main

namespace Window {
class SessionController;
} // namespace Window

namespace TgLite {

// Номер сборки (ггммддчч); подставляет скрипт сборки. По нему работает обновление.
inline constexpr auto kBuild = 26112012;

void Start();
void Stop();
void CheckUpdates(bool manual, bool install = false);
// Кнопка ↻ над чатами: проверить и сразу поставить новую версию (не во время звонка или записи голосового).
void UpdateNow();
// Обновления копятся: сами не ставятся и не всплывают, только точка на шестерёнке и список в Настройках Плюма.
[[nodiscard]] bool UpdateReady();
[[nodiscard]] rpl::producer<bool> UpdateReadyValue();
[[nodiscard]] bool HideStories(); // по умолчанию да, меняется в окне Plume, действует после перезапуска
[[nodiscard]] bool HideRecentSearch(); // по умолчанию да: в пустом поиске нет «Недавних» и частых собеседников
// Архив без мусора: чужие каналы и открытые группы в архиве не показываются (по умолчанию да).
[[nodiscard]] bool HideArchiveJunk();
[[nodiscard]] bool ArchiveJunkHidden(not_null<const History*> history);
void SetHideArchiveJunk(not_null<Main::Session*> session, bool enabled);
[[nodiscard]] bool HideTaktBot();
[[nodiscard]] bool TaktBotHidden(not_null<const History*> history);
void SetHideTaktBot(not_null<Main::Session*> session, bool enabled);
// Бот Маяка (@mayak52_bot) спрятан из списка чатов: Маяк — кнопкой рядом с Помощником. Уведомления от него приходят.
[[nodiscard]] bool HideMayakBot();
[[nodiscard]] bool MayakBotHidden(not_null<const History*> history);
void SetHideMayakBot(not_null<Main::Session*> session, bool enabled);
// Чужие боты в архиве тоже не показываются (по умолчанию да; свои и бот Такт остаются).
[[nodiscard]] bool HideArchiveBots();
void SetHideArchiveBots(not_null<Main::Session*> session, bool enabled);
// Тихие группы: больше 30 непрочитанных, вы не админ — без уведомлений, кроме упоминаний (по умолчанию да).
[[nodiscard]] bool QuietGroups();
[[nodiscard]] bool QuietGroup(not_null<const History*> history);
void SetQuietGroups(bool enabled);
// «Сводка» убрана (21.11.2026): всегда false, шумные чаты видны в списке.
[[nodiscard]] bool NoisyDigest();
[[nodiscard]] bool NoisyHidden(not_null<const History*> history);
// Своё сообщение в группе или канале: такой чат 14 дней не считается шумным.
void NoteOwnMessage(not_null<HistoryItem*> item);
// «Ждут меня»: кто ждёт вашего ответа (из основного списка и архива) — на месте списка чатов,
// в той же панели, что «Свои». toggle: повторное нажатие кнопки закрывает список.
void ShowWaitingList(not_null<Window::SessionController*> controller, bool toggle = false);
void ShowBoardList(not_null<Window::SessionController*> controller, bool toggle = false);
[[nodiscard]] int BoardAttentionCount(not_null<Main::Session*> session);
[[nodiscard]] rpl::producer<int> BoardAttentionValue(not_null<Main::Session*> session);

[[nodiscard]] QString ChatStatus(not_null<History*> history);
[[nodiscard]] QString ChatStatusLabel(not_null<History*> history);
[[nodiscard]] TimeId ChatStatusSince(not_null<History*> history);
[[nodiscard]] QString ChatStatusMenuTitle(not_null<History*> history);
void SetChatStatus(
	not_null<Main::Session*> session,
	not_null<PeerData*> peer,
	const QString &code);
[[nodiscard]] rpl::producer<> ChatStatusesChanged();
void FillChatStatusMenu(
	not_null<Ui::PopupMenu*> menu,
	not_null<Window::SessionController*> controller,
	not_null<History*> history);

// «По одному»: ждущие ответа из основного списка — по одному чату, он открыт справа незаметно.
// В той же панели: «✓ Прочитано», «Позже», «← Назад»; ответ в чате = прочитано и следующий.
void ShowInboxList(not_null<Window::SessionController*> controller, bool toggle = false);
// Сводка: непрочитанные, кто шумит, что спрятано, и выход из заброшенных каналов и групп.
void ShowSummaryBox(not_null<Window::SessionController*> controller);
// «Разбор чатов»: люди из основного списка по одному — в архив, в контакты или оставить; сразу всех — в архив.
void ShowTriageBox(not_null<Window::SessionController*> controller);

// Общие настройки на телефоне, ПК и Mac (plume.amdiveev.ru/api/settings/<id>, синхронизация — tglite_ai.cpp).
[[nodiscard]] QJsonObject PendingChatStatusEdits();
[[nodiscard]] QJsonObject SyncedSettings(
	const QJsonObject &remote,
	const QJsonObject &statusEdits);
bool ApplySyncedChatStatuses(
	const QJsonObject &settings,
	qint64 updated,
	const QJsonObject &confirmedEdits = {});
[[nodiscard]] qint64 SettingsUpdated();
void SetSettingsUpdated(qint64 updated);
bool ApplySyncedSettings(const QJsonObject &settings, qint64 updated);
void ShowPlumeBox(not_null<Window::SessionController*> controller);
void ShowSettingsBox(not_null<Window::SessionController*> controller);

// Фокус-режим: для всех «не в сети», выбранные личные чаты спрятаны из списка и без уведомлений.
// Все уведомления выключены одним переключателем (центр и настройки Плюма).
[[nodiscard]] bool MuteAll();
[[nodiscard]] rpl::producer<bool> MuteAllValue();
void SetMuteAll(not_null<Window::SessionController*> controller, bool enabled);
[[nodiscard]] bool FocusActive();
[[nodiscard]] bool FocusHidden(not_null<const History*> history);
[[nodiscard]] rpl::producer<bool> FocusValue();
void SetFocus(not_null<Window::SessionController*> controller, bool enabled);
void ShowFocusBox(not_null<Window::SessionController*> controller);
[[nodiscard]] bool GhostActive();
[[nodiscard]] rpl::producer<bool> GhostValue();
void SetGhost(not_null<Window::SessionController*> controller, bool enabled);

// «Свои» (внутри — quiet): чаты выделены в списке и папках, без уведомлений
// Вход — «Свои» над папками, непрочитанное — точкой на этой кнопке. tglite.json → quietChats (id чатов строками), общий с телефоном.
[[nodiscard]] bool IsQuiet(not_null<PeerData*> peer);
void SetQuiet(not_null<Main::Session*> session, not_null<PeerData*> peer, bool quiet);
[[nodiscard]] std::vector<not_null<History*>> QuietChats(not_null<Main::Session*> session);
[[nodiscard]] rpl::producer<int> QuietUnreadValue(not_null<Main::Session*> session);
// Список «Своих» открывается на месте списка чатов, «←» возвращает обычный список.
// toggle: повторное нажатие кнопки «Свои» закрывает уже открытый список.
void ShowQuietList(not_null<Window::SessionController*> controller, bool toggle = false);
[[nodiscard]] Ui::RpWidget *CreateQuietList(
	not_null<QWidget*> parent,
	not_null<Window::SessionController*> controller);
// Скрывает список «Своих» на время поиска, открытой папки или узкой колонки, не закрывая его.
void SetQuietListAllowed(not_null<Ui::RpWidget*> list, bool allowed);

// «Отложить ответ»: до срока чат не в списке (если не было нового), в срок — первым в «Ждут меня»
// с пометкой «Пора ответить». tglite.json → snoozedChats, общий с телефоном. Список — «Плюм» → «Отложено».
[[nodiscard]] bool SnoozeHidden(not_null<const History*> history);
[[nodiscard]] bool IsSnoozed(not_null<const History*> history);
[[nodiscard]] bool SnoozeDue(not_null<const History*> history);
void ShowSnoozeBox(not_null<Window::SessionController*> controller, not_null<History*> history);
void ShowSnoozedBox(not_null<Window::SessionController*> controller);

// «Прочитать незаметно»: пока открыт так открытый чат, отметка «прочитано» и «прослушано» не уходит.
[[nodiscard]] bool StealthReading(not_null<const History*> history);
void OpenStealth(not_null<Window::SessionController*> controller, not_null<PeerData*> peer);
void MarkStealthRead(not_null<History*> history);

// Скрытые аккаунты (до 30 аккаунтов в Плюме): не видны в списке аккаунтов, кроме открытого,
// без уведомлений и счётчика непрочитанных. tglite.json → hiddenAccounts (id пользователей).
[[nodiscard]] bool AccountHidden(not_null<Main::Account*> account);
[[nodiscard]] rpl::producer<> HiddenAccountsChanges();
void SetAccountHidden(not_null<Main::Account*> account, bool hidden);
void ShowHiddenAccountsBox(not_null<Window::SessionController*> controller);

} // namespace TgLite
