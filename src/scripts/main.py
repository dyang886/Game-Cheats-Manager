import ctypes
from ctypes import wintypes
import hashlib
import json
import os
from queue import Queue
import shutil
import stat
import subprocess
import sys
import tempfile
import webbrowser

from PyQt6.QtCore import Qt, QTimer
from PyQt6.QtGui import QAction, QColor, QFont, QFontDatabase, QIcon, QPainter, QPixmap
from PyQt6.QtNetwork import QLocalServer, QLocalSocket
from PyQt6.QtWidgets import QApplication, QFileDialog, QGridLayout, QHBoxLayout, QLabel, QLineEdit, QListWidgetItem, QMainWindow, QMenu, QMessageBox, QStatusBar, QSystemTrayIcon, QVBoxLayout, QWidget
from tendo import singleton
from PyQt6.QtSvg import QSvgRenderer
from PyQt6.QtSvgWidgets import QSvgWidget

import edge_routes
import style_sheet
from config import *
from widgets.custom_dialogs import AboutDialog, AnnouncementDialog, CopyRightWarning, SettingsDialog, TrainerUploadDialog
from widgets.custom_widgets import CustomButton, LargerActionIconStyle, MultilingualListWidget, SegmentedProgressBar, StatusMessageWidget, ToastNotification, WrappedMessageDelegate
from widgets.trainer_management import TrainerManagementDialog
from threads.download_base_thread import DownloadBaseThread
from threads.download_display_thread import DownloadDisplayThread
from threads.download_trainers_thread import DownloadTrainersThread
from threads.other_threads import AnnouncementFetchWorker, FetchCTData, FetchFlingData, FetchGCMData, FetchTrainerTranslations, FetchXiaoXingData, PathChangeThread, UpdateWorker, VersionFetchWorker
from threads.update_trainers_thread import UpdateTrainers


# Pipe names are machine-wide
INSTANCE_SERVER_NAME = f"GameCheatsManager-{os.environ.get('USERNAME', '')}"


class GameCheatsManager(QMainWindow):

    def __init__(self):
        super().__init__()

        # Single instance check and basic UI setup
        try:
            self.single_instance_checker = singleton.SingleInstance()
        except singleton.SingleInstanceException:
            self.show_running_instance()
            sys.exit(1)
        except Exception as e:
            print(str(e))

        # A second launch connects here to show the window; UserAccessOption admits it even if this instance is elevated
        self.instanceServer = QLocalServer(self)
        self.instanceServer.setSocketOptions(QLocalServer.SocketOption.UserAccessOption)
        self.instanceServer.newConnection.connect(self.on_instance_connection)
        self.instanceServer.listen(INSTANCE_SERVER_NAME)

        self.setWindowTitle("Game Cheats Manager")
        self.setWindowIcon(QIcon(resource_path("assets/logo.ico")))
        self.setMinimumSize(700, 520)

        # Links
        self.websiteLink = "https://gamezonelabs.com"
        self.allTrainersLink = "https://gamezonelabs.com/products/gcm/trainers"
        self.submissionsLink = "https://gamezonelabs.com/products/gcm/submissions"
        self.githubLink = "https://github.com/dyang886/Game-Cheats-Manager"
        self.bilibiliLink = "https://space.bilibili.com/256673766"

        # Variable management
        self.installedSearchEntryPrompt = tr("Search for installed trainers")
        self.downloadSearchEntryPrompt = tr("Enter keywords to download trainers")
        self.trainerDownloadPath = os.path.normpath(settings["downloadPath"])

        self.trainers = {}  # Store installed trainers: {trainer name: trainer path}
        self.searchable = True  # able to search online trainers or not
        self.downloadable = False  # able to double click on download list or not
        self.downloadQueue = Queue()
        self.downloadProgressBar = None
        self.downloadProgressLabel = None
        self.downloadProgressItem = None
        self.currentlyDownloading = False
        self.downloadingCE = False  # Cheat Engine download queued or in progress
        self.lastInstalledTrainers = []  # highlighted in the installed list once the download ends
        self.currentlyUpdatingTrainers = False
        self.trainerUpdatePending = False  # an interval's trainer update, waiting for its data fetches to finish
        self.currentlyUpdatingGCM = False
        self.currentlyUpdatingFling = False
        self.currentlyUpdatingXiaoXing = False
        self.currentlyUpdatingCT = False
        self.currentlyUpdatingTrans = False
        self.currentlyUpdatingApp = False

        # Window references
        self.settings_window = None
        self.about_window = None
        self.trainer_manage_window = None
        self.trainer_upload_window = None

        # Main widget group
        centralWidget = QWidget(self)
        self.setCentralWidget(centralWidget)
        mainLayout = QGridLayout(centralWidget)
        mainLayout.setSpacing(15)
        mainLayout.setContentsMargins(30, 20, 30, 10)
        centralWidget.setLayout(mainLayout)
        self.init_settings()

        # Menu setup
        menu = self.menuBar()

        # Options menu
        optionMenu = menu.addMenu(tr("Options"))

        settingsAction = QAction(tr("Settings"), self)
        settingsAction.triggered.connect(self.open_settings)
        optionMenu.addAction(settingsAction)

        importAction = QAction(tr("Import Trainers"), self)
        importAction.triggered.connect(self.import_files)
        optionMenu.addAction(importAction)

        openDirectoryAction = QAction(tr("Open Trainer Download Path"), self)
        openDirectoryAction.triggered.connect(self.open_trainer_directory)
        optionMenu.addAction(openDirectoryAction)

        whiteListAction = QAction(tr("Add Paths to Whitelist"), self)
        whiteListAction.triggered.connect(self.add_whitelist)
        optionMenu.addAction(whiteListAction)

        aboutAction = QAction(tr("About"), self)
        aboutAction.triggered.connect(self.open_about)
        optionMenu.addAction(aboutAction)

        # Data update menu
        dataMenu = menu.addMenu(tr("Data Update"))

        updateTranslations = QAction(tr("Update Translation Data"), self)
        updateTranslations.triggered.connect(self.fetch_trainer_translations)
        dataMenu.addAction(updateTranslations)

        updateTrainerSearchData = QAction(tr("Update Trainer Search Data"), self)
        updateTrainerSearchData.triggered.connect(self.fetch_trainer_search_data)
        dataMenu.addAction(updateTrainerSearchData)

        updateTrainers = QAction(tr("Update Trainers"), self)
        updateTrainers.triggered.connect(lambda: self.update_trainers(auto_check=False))
        dataMenu.addAction(updateTrainers)

        # Trainer management menu
        trainerManagement = QAction(tr("Trainer Management"), self)
        trainerManagement.triggered.connect(self.open_trainer_management)
        menu.addAction(trainerManagement)

        # Upload menu
        uploadTrainerAction = QAction(tr("Upload Trainer"), self)
        uploadTrainerAction.triggered.connect(self.open_trainer_upload)
        menu.addAction(uploadTrainerAction)

        # Browse all trainers menu
        browseAllTrainersAction = QAction(tr("Browse All Trainers"), self)
        browseAllTrainersAction.triggered.connect(self.browse_all_trainers)
        menu.addAction(browseAllTrainersAction)

        # System tray icon
        self.trayIcon = QSystemTrayIcon(QIcon(resource_path("assets/logo.ico")), self)
        self.trayIcon.setToolTip("Game Cheats Manager")
        self.trayIcon.activated.connect(self.on_tray_activated)
        trayMenu = QMenu(self)

        showWindowAction = QAction(tr("Show Window"), self)
        showWindowAction.triggered.connect(self.restore_window)
        trayMenu.addAction(showWindowAction)

        exitAction = QAction(tr("Exit"), self)
        exitAction.triggered.connect(self.exit_app)
        trayMenu.addAction(exitAction)

        self.trayIcon.setContextMenu(trayMenu)
        self.trayIcon.setVisible(settings["minimizeToTrayOnClose"])

        # Status bar setup
        self.statusbar = QStatusBar()
        self.setStatusBar(self.statusbar)

        # ===========================================================================
        # Column 1 - trainers
        # ===========================================================================
        trainersLayout = QVBoxLayout()
        trainersLayout.setSpacing(10)
        mainLayout.addLayout(trainersLayout, 0, 0)

        # Search installed trainers
        installedSearchLayout = QHBoxLayout()
        installedSearchLayout.setSpacing(10)
        installedSearchLayout.setContentsMargins(20, 0, 20, 0)
        trainersLayout.addLayout(installedSearchLayout)

        searchSvg = '<svg xmlns="http://www.w3.org/2000/svg" height="10" viewBox="0 0 512 512"><path fill="gray" d="M416 208c0 45.9-14.9 88.3-40 122.7L502.6 457.4c12.5 12.5 12.5 32.8 0 45.3s-32.8 12.5-45.3 0L330.7 376c-34.4 25.2-76.8 40-122.7 40C93.1 416 0 322.9 0 208S93.1 0 208 0S416 93.1 416 208zM208 352a144 144 0 1 0 0-288 144 144 0 1 0 0 288z"/></svg>'
        searchSvgWidget = QSvgWidget()
        searchSvgWidget.renderer().load(searchSvg.encode('utf-8'))
        searchSvgWidget.setFixedSize(22, 22)
        installedSearchLayout.addWidget(searchSvgWidget)

        self.installedSearchEntry = QLineEdit()
        installedSearchLayout.addWidget(self.installedSearchEntry)
        self.installedSearchEntry.setPlaceholderText(self.installedSearchEntryPrompt)
        self.installedSearchEntry.textChanged.connect(self.update_list)

        # Display installed trainers
        self.installedListBox = MultilingualListWidget()
        self.installedListBox.itemActivated.connect(self.launch_trainer)
        trainersLayout.addWidget(self.installedListBox)

        # Launch and delete buttons
        bottomLayout = QHBoxLayout()
        bottomLayout.setSpacing(6)
        trainersLayout.addLayout(bottomLayout)

        self.launchButton = CustomButton(tr("Launch"))
        bottomLayout.addWidget(self.launchButton)
        self.launchButton.clicked.connect(self.launch_trainer)

        self.deleteButton = CustomButton(tr("Delete"))
        bottomLayout.addWidget(self.deleteButton)
        self.deleteButton.clicked.connect(self.delete_trainer)

        # ===========================================================================
        # Column 2 - downloads
        # ===========================================================================
        downloadsLayout = QVBoxLayout()
        downloadsLayout.setSpacing(10)
        mainLayout.addLayout(downloadsLayout, 0, 1)

        # Search online trainers
        downloadSearchLayout = QHBoxLayout()
        downloadSearchLayout.setSpacing(10)
        downloadSearchLayout.setContentsMargins(20, 0, 20, 0)
        downloadsLayout.addLayout(downloadSearchLayout)

        downloadSearchSvgWidget = QSvgWidget()
        downloadSearchSvgWidget.renderer().load(searchSvg.encode('utf-8'))
        downloadSearchSvgWidget.setFixedSize(22, 22)
        downloadSearchLayout.addWidget(downloadSearchSvgWidget)

        self.downloadSearchEntry = QLineEdit()
        actionIconStyle = LargerActionIconStyle(self.downloadSearchEntry.style())
        actionIconStyle.setParent(self.downloadSearchEntry)
        self.downloadSearchEntry.setStyle(actionIconStyle)
        self.downloadSearchEntry.setPlaceholderText(self.downloadSearchEntryPrompt)
        self.downloadSearchEntry.returnPressed.connect(self.on_enter_press)

        enterSvg = '<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none"><path d="M20 7V8.2C20 9.88016 20 10.7202 19.673 11.362C19.3854 11.9265 18.9265 12.3854 18.362 12.673C17.7202 13 16.8802 13 15.2 13H4M4 13L8 9M4 13L8 17" stroke="gray" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"/></svg>'
        enterActionRenderer = QSvgRenderer(enterSvg.encode('utf-8'))
        enterActionPixmap = QPixmap(32, 32)
        enterActionPixmap.fill(Qt.GlobalColor.transparent)
        enterActionPainter = QPainter(enterActionPixmap)
        enterActionRenderer.render(enterActionPainter)
        enterActionPainter.end()
        self.downloadSearchAction = self.downloadSearchEntry.addAction(
            QIcon(enterActionPixmap), QLineEdit.ActionPosition.TrailingPosition
        )
        self.downloadSearchAction.triggered.connect(self.on_enter_press)
        downloadSearchLayout.addWidget(self.downloadSearchEntry)

        # Display trainer search results
        self.downloadListBox = MultilingualListWidget()
        self.downloadListBox.setItemDelegate(WrappedMessageDelegate(self.downloadListBox))
        self.downloadListBox.itemActivated.connect(self.on_download_start)
        downloadsLayout.addWidget(self.downloadListBox)

        # Change trainer download path
        changeDownloadPathLayout = QVBoxLayout()
        changeDownloadPathLayout.setSpacing(2)
        downloadsLayout.addLayout(changeDownloadPathLayout)

        changeDownloadPathLayout.addWidget(QLabel(tr("Trainer download path:")))

        downloadPathLayout = QHBoxLayout()
        downloadPathLayout.setSpacing(5)
        changeDownloadPathLayout.addLayout(downloadPathLayout)

        self.downloadPathEntry = QLineEdit()
        self.downloadPathEntry.setReadOnly(True)
        self.downloadPathEntry.setText(self.trainerDownloadPath)
        downloadPathLayout.addWidget(self.downloadPathEntry)

        self.fileDialogButton = CustomButton("...")
        downloadPathLayout.addWidget(self.fileDialogButton)
        self.fileDialogButton.clicked.connect(self.change_path)

        self.show_cheats()
        self.cleanup_launch_junctions()

        # Show warning pop up
        if settings["showWarning"]:
            dialog = CopyRightWarning(self)
            dialog.show()

        # Check for server announcements
        self.announcementFetcher = AnnouncementFetchWorker()
        self.announcementFetcher.announcementFetched.connect(self.show_announcement)
        self.announcementFetcher.start()

        # Check for software update
        if settings['checkAppUpdate']:
            self.versionFetcher = VersionFetchWorker('GCM')
            self.versionFetcher.versionFetched.connect(lambda latest_version: self.send_notification(True, latest_version))
            self.versionFetcher.fetchFailed.connect(lambda: self.send_notification(False))
            self.versionFetcher.start()

        # Update database, trainer update
        self.timer = QTimer(self)
        self.timer.timeout.connect(self.on_main_interval)
        self.on_main_interval()
        self.timer.start(3600000)

    # ===========================================================================
    # Core functions
    # ===========================================================================
    def closeEvent(self, event):
        if settings["minimizeToTrayOnClose"]:
            event.ignore()
            self.hide()
        else:
            self.exit_app()

    def exit_app(self):
        self.cleanup_launch_junctions()
        os._exit(0)

    def restore_window(self):
        self.setWindowState(self.windowState() & ~Qt.WindowState.WindowMinimized)
        self.show()
        self.raise_()
        self.activateWindow()

    def update_tray_icon(self):
        self.trayIcon.setVisible(settings["minimizeToTrayOnClose"])
        # Never leave the window hidden with no tray icon to bring it back
        if not settings["minimizeToTrayOnClose"] and self.isHidden():
            self.restore_window()

    def on_tray_activated(self, reason):
        if reason == QSystemTrayIcon.ActivationReason.Trigger:
            self.restore_window()

    @staticmethod
    def show_running_instance():
        # ASFW_ANY: let the running instance take the foreground
        ctypes.windll.user32.AllowSetForegroundWindow(-1)
        socket = QLocalSocket()
        socket.connectToServer(INSTANCE_SERVER_NAME)
        if socket.waitForConnected(1000):
            socket.disconnectFromServer()

    def on_instance_connection(self):
        while self.instanceServer.hasPendingConnections():
            self.instanceServer.nextPendingConnection().deleteLater()
        self.restore_window()

    def show_announcement(self, data):
        dialog = AnnouncementDialog(data, self)
        dialog.show()
        self.announcementFetcher.quit()

    def start_update(self, version):
        if self.currentlyUpdatingApp:
            return

        self.currentlyUpdatingApp = True
        s3_path = f'GCM/Game Cheats Manager Setup {version}.exe'
        self.updateWorker = UpdateWorker(s3_path, self)
        self.updateWorker.message.connect(self.on_status_load)
        self.updateWorker.update.connect(self.on_status_update)
        self.updateWorker.urlFetched.connect(lambda url: self.launch_updater(s3_path, url))
        self.updateWorker.finished.connect(self.on_interval_finished)
        self.updateWorker.start()

    def launch_updater(self, s3_path, signed_url):
        try:
            pid = str(os.getpid())
            params = (
                f'--pid {pid} --s3-path "{s3_path}" --url "{signed_url}"'
                f' --theme {settings["theme"]} --language {settings["language"]}'
            )
            # Server-picked routes (China only)
            plan = edge_routes.plan_for(signed_url)
            if plan:
                params += f' --routes {",".join(plan["exploit"])}'
            result = ctypes.windll.shell32.ShellExecuteW(0, "runas", updater_path, params, None, 1)
            if result <= 32:
                raise OSError(f"ShellExecuteW failed with code {result}")

        except OSError:
            QMessageBox.critical(self, tr("Failure"), tr("Failed to update application"))

    def send_notification(self, success, latest_version=0):
        # Keep a reference to prevent garbage collection
        self._active_toast = None

        if success and is_newer_version(latest_version):
            title = tr('Update Available')
            message = tr('New version found: {old_version} ➜ {new_version}').format(
                old_version=APP_VERSION,
                new_version=latest_version
            ) + '\n' + tr('Would you like to update now?')

            self._active_toast = ToastNotification(
                title=title,
                message=message,
                notification_type="update",
            )
            self._active_toast.action_accepted.connect(lambda: self.start_update(latest_version))
            self._active_toast.show_notification()

        elif not success:
            title = tr('Update Check Failed')
            message = tr('Failed to check for software update. You can navigate to `Options` ➜ `About` to check for updates manually.')

            self._active_toast = ToastNotification(
                title=title,
                message=message,
                notification_type="error",
            )
            self._active_toast.show_notification()

        self.versionFetcher.quit()

    def init_settings(self):
        if settings["theme"] == "dark":
            style = style_sheet.black
        elif settings["theme"] == "light":
            style = style_sheet.white

        # Ties the native title bar to the app theme; it otherwise follows the Windows theme
        QApplication.styleHints().setColorScheme(
            Qt.ColorScheme.Dark if settings["theme"] == "dark" else Qt.ColorScheme.Light
        )

        style = style.format(
            check_mark=checkMark_path,
            drop_down_arrow=dropDownArrow_path,
            scroll_bar_top=upArrow_path,
            scroll_bar_bottom=downArrow_path,
            scroll_bar_left=leftArrow_path,
            scroll_bar_right=rightArrow_path,
        )
        self.setStyleSheet(style)

    def on_enter_press(self):
        keyword = self.downloadSearchEntry.text()
        if keyword and self.searchable:
            self.download_display(keyword)

    def on_download_start(self, item):
        index = self.downloadListBox.row(item)
        if index >= 0 and self.downloadable:
            self.download_trainers(index)

    def disable_download_widgets(self):
        self.downloadSearchEntry.setEnabled(False)
        self.fileDialogButton.setEnabled(False)

    def enable_download_widgets(self):
        self.downloadSearchEntry.setEnabled(True)
        self.fileDialogButton.setEnabled(True)

    def disable_all_widgets(self):
        self.downloadSearchEntry.setEnabled(False)
        self.fileDialogButton.setEnabled(False)
        self.installedSearchEntry.setEnabled(False)
        self.launchButton.setEnabled(False)
        self.deleteButton.setEnabled(False)

    def enable_all_widgets(self):
        self.downloadSearchEntry.setEnabled(True)
        self.fileDialogButton.setEnabled(True)
        self.installedSearchEntry.setEnabled(True)
        self.launchButton.setEnabled(True)
        self.deleteButton.setEnabled(True)

    def update_list(self):
        search_text = self.installedSearchEntry.text().lower()
        if search_text == "":
            self.show_cheats()
            return

        self.installedListBox.clear()
        for trainerName in self.trainers.keys():
            if search_text in trainerName.lower():
                self.installedListBox.addItem(trainerName)

    def show_cheats(self):
        self.installedListBox.clear()
        self.trainers = {}
        try:
            entries = sorted(
                os.scandir(self.trainerDownloadPath),
                key=trainer_sort_key(lambda dirent: dirent.name, ignore_prefix=not settings["sortByOrigin"])
            )
        except OSError as e:
            print(f"Error listing trainer download path {self.trainerDownloadPath}: {e}")
            return

        for trainer in entries:
            if trainer.name == TRAINER_BACKUP_DIRECTORY:
                continue

            try:
                trainerPath = os.path.normpath(trainer.path)
                if os.path.isfile(trainerPath):
                    trainerName, trainerExt = os.path.splitext(os.path.basename(trainerPath))
                    if trainerExt.lower() in DEFAULT_TRAINER_EXTENSIONS and os.path.getsize(trainerPath) != 0:
                        self.installedListBox.addItem(trainerName)
                        self.trainers[trainerName] = trainerPath
                else:
                    exe_exclusions = ["flashplayer_22.0.0.210_ax_debug.exe"]
                    trainerName = os.path.basename(trainerPath)

                    # Check gcm_info.json for custom extension
                    gcm_info_path = os.path.join(trainerPath, "gcm_info.json")
                    custom_ext = ""
                    if os.path.exists(gcm_info_path):
                        try:
                            with open(gcm_info_path, 'r', encoding='utf-8') as f:
                                custom_ext = json.load(f).get("extension", "").strip()
                        except Exception as e:
                            print(f"Error reading gcm_info.json at {gcm_info_path}: {e}")

                    # Determine target extensions: use custom if specified, otherwise defaults
                    if custom_ext.lower() == "none":
                        self.installedListBox.addItem(trainerName)
                        self.trainers[trainerName] = trainerPath
                        continue

                    matched_path = None
                    if "." in custom_ext:
                        # A file name, optionally nested (e.g. "bin/Trainer.exe") — resolve directly
                        candidate = os.path.normpath(os.path.join(trainerPath, custom_ext))
                        if os.path.isfile(candidate):
                            matched_path = candidate
                    else:
                        target_exts = ("." + custom_ext.lower(),) if custom_ext else DEFAULT_TRAINER_EXTENSIONS
                        for ext in target_exts:
                            for file in os.scandir(trainerPath):
                                if file.is_file() and os.path.splitext(file.name)[1].lower() == ext and file.name not in exe_exclusions:
                                    matched_path = os.path.normpath(file.path)
                                    break
                            if matched_path:
                                break

                    if matched_path:
                        self.installedListBox.addItem(trainerName)
                        self.trainers[trainerName] = matched_path
                    elif os.path.exists(gcm_info_path):
                        self.installedListBox.addItem(trainerName)
                        self.trainers[trainerName] = trainerPath

            except Exception as e:
                print(f"Skipping trainer entry {trainer.path}: {e}")

    def cleanup_launch_junctions(self):
        temp_dir = tempfile.gettempdir()
        try:
            for item in os.listdir(temp_dir):
                if item.startswith("GCM_Launch_"):
                    junction_path = os.path.join(temp_dir, item)
                    try:
                        os.rmdir(junction_path)
                    except Exception:
                        pass
        except Exception as e:
            print(f"Error during junction cleanup: {e}")

    def get_ascii_launch_path(self, original_path):
        # 1. Check if the entire path is already purely ASCII
        try:
            original_path.encode('ascii')
            return original_path
        except UnicodeEncodeError:
            pass

        # 2. Try Windows Short Path (8.3 format)
        _GetShortPathNameW = ctypes.windll.kernel32.GetShortPathNameW
        _GetShortPathNameW.argtypes = [wintypes.LPCWSTR, wintypes.LPWSTR, wintypes.DWORD]
        _GetShortPathNameW.restype = wintypes.DWORD

        output_buf_size = _GetShortPathNameW(original_path, None, 0)
        if output_buf_size > 0:
            output_buf = ctypes.create_unicode_buffer(output_buf_size)
            _GetShortPathNameW(original_path, output_buf, output_buf_size)
            short_path = output_buf.value
            try:
                short_path.encode('ascii')
                return short_path
            except UnicodeEncodeError:
                pass

        # 3. Ultimate Fallback: Unique Directory Junction in %TEMP%
        temp_dir = tempfile.gettempdir()
        original_dir = os.path.dirname(original_path)
        original_name = os.path.basename(original_path)

        # Create a short, stable hash of the directory path to prevent collisions
        # e.g., "GCM_Launch_8a4f9b2c"
        path_hash = hashlib.md5(original_dir.encode('utf-8')).hexdigest()[:8]
        junction_dir = os.path.join(temp_dir, f"GCM_Launch_{path_hash}")

        # Remove old junction if it exists
        if os.path.exists(junction_dir):
            try:
                os.rmdir(junction_dir)
            except Exception:
                pass

        # If it doesn't exist (or was successfully removed), create the new junction
        if not os.path.exists(junction_dir):
            try:
                command = f'mklink /J "{junction_dir}" "{original_dir}"'
                subprocess.run(command, shell=True, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            except Exception as e:
                print(f"Failed to create ASCII junction fallback: {e}")
                return original_path

        return os.path.join(junction_dir, original_name)

    def prompt_cheat_engine_install(self):
        if self.downloadingCE:
            QMessageBox.information(self, tr("Attention"), tr("Cheat Engine is already being downloaded, please wait for it to finish."))
            return

        msg_box = QMessageBox(
            QMessageBox.Icon.Question,
            tr("Cheat Engine Required"),
            tr(".ct/.cetrainer files can only be launched through Cheat Engine, but no Cheat Engine installation is currently set.") + "\n\n" +
            tr("If you already have Cheat Engine installed, select its installation path under '{trainer_management} → Cheat Engine'.").format(trainer_management=tr("Trainer Management")) + "\n\n" +
            tr("Otherwise, would you like to download Cheat Engine now?"),
            QMessageBox.StandardButton.Yes | QMessageBox.StandardButton.No,
            self
        )

        yes_button = msg_box.button(QMessageBox.StandardButton.Yes)
        yes_button.setText(tr("Yes"))
        no_button = msg_box.button(QMessageBox.StandardButton.No)
        no_button.setText(tr("No"))
        reply = msg_box.exec()

        if reply == QMessageBox.StandardButton.Yes:
            self.download_cheat_engine()

    def download_cheat_engine(self):
        # A copy downloaded earlier is adopted instead of downloaded again
        existingPath = findCEInstallPath(gcm=True)
        if existingPath:
            self.on_cheat_engine_installed(existingPath)
            QMessageBox.information(self, tr("Success"), tr("Cheat Engine has already been downloaded in GCM, its installation path has been updated."))
            return

        ce_entry = DownloadBaseThread.find_cheat_engine_entry()
        if not ce_entry or not ce_entry.get("url"):
            QMessageBox.critical(self, tr("Error"), tr("Could not find Cheat Engine in the trainer database, please update GCM data and try again."))
            return

        # Appended so the indexes of any listed search results stay valid
        DownloadBaseThread.trainer_urls.append(ce_entry)
        self.enqueue_download(len(DownloadBaseThread.trainer_urls) - 1, self.trainers, self.trainerDownloadPath, None)

    def on_cheat_engine_installed(self, cePath):
        settings["cePath"] = os.path.normpath(cePath)
        apply_settings(settings)

        if self.trainer_manage_window is not None and self.trainer_manage_window.isVisible():
            self.trainer_manage_window.ceInstallLineEdit.setText(settings["cePath"])
            self.trainer_manage_window.checkCEInstallStatus()

    def launch_trainer(self):
        try:
            selection = self.installedListBox.currentRow()
            if selection != -1:
                trainerName = self.installedListBox.item(selection).text()
                originalPath = os.path.normpath(self.trainers[trainerName])

                # Folder-only trainer (no launchable file) — open the folder
                if os.path.isdir(originalPath):
                    os.startfile(originalPath)
                    return

                trainerExt = os.path.splitext(originalPath)[1].lower()

                # Cheat tables are always opened with the configured Cheat Engine installation
                if trainerExt in [".ct", ".cetrainer"]:
                    ceExecutable = getCEExecutable()
                    if not ceExecutable:
                        self.prompt_cheat_engine_install()
                        return

                    if settings["safePath"]:
                        ceExecutable = self.get_ascii_launch_path(ceExecutable)
                        trainerPath = self.get_ascii_launch_path(originalPath)
                    else:
                        trainerPath = originalPath

                    print(f"Cheat Engine launch path: {ceExecutable}")
                    print(f"Cheat table launch path: {trainerPath}")
                    verb = "runas" if settings["launchCTAsAdmin"] else "open"
                    result = ctypes.windll.shell32.ShellExecuteW(
                        None, verb, ceExecutable, f'"{trainerPath}"', os.path.dirname(ceExecutable), 1
                    )
                    self.on_trainer_launched(result)
                    return

                # Get a safe ASCII path to prevent legacy trainers from crashing
                if settings["safePath"]:
                    trainerPath = self.get_ascii_launch_path(originalPath)
                else:
                    trainerPath = originalPath
                print(f"Trainer launch path: {trainerPath}")
                trainerDir = os.path.dirname(trainerPath)

                # Cheat Engine has its own administrator-launch setting
                isCheatEngine = os.path.basename(originalPath).lower() == CE_EXECUTABLE.lower()

                launchAsAdmin = settings["launchCTAsAdmin"] if isCheatEngine else settings["launchAsAdmin"]
                verb = "runas" if launchAsAdmin and trainerExt == ".exe" else "open"
                result = ctypes.windll.shell32.ShellExecuteW(
                    None, verb, trainerPath, None, trainerDir, 1
                )
                self.on_trainer_launched(result)
        except Exception as e:
            print(str(e))

    def on_trainer_launched(self, result):
        # ShellExecuteW returns above 32 on success
        if result > 32 and settings["minimizeOnTrainerLaunch"]:
            self.showMinimized()

    def delete_trainer(self):
        index = self.installedListBox.currentRow()
        if index != -1:
            trainerName = self.installedListBox.item(index).text()
            trainerPath = self.trainers[trainerName]

            msg_box = QMessageBox(
                QMessageBox.Icon.Question,
                tr('Delete trainer'),
                tr('Are you sure you want to delete ') + f"{trainerName}?",
                QMessageBox.StandardButton.Yes | QMessageBox.StandardButton.No,
                self
            )

            yes_button = msg_box.button(QMessageBox.StandardButton.Yes)
            yes_button.setText(tr("Confirm"))
            no_button = msg_box.button(QMessageBox.StandardButton.No)
            no_button.setText(tr("Cancel"))
            reply = msg_box.exec()

            if reply == QMessageBox.StandardButton.Yes:
                try:
                    if os.path.isdir(trainerPath):
                        shutil.rmtree(trainerPath)
                    else:
                        os.chmod(trainerPath, stat.S_IWRITE)
                        parent_dir = os.path.dirname(trainerPath)
                        if os.path.basename(parent_dir) == trainerName:
                            shutil.rmtree(parent_dir)
                        else:
                            os.remove(trainerPath)
                    self.installedListBox.takeItem(index)
                    self.show_cheats()
                except PermissionError as e:
                    QMessageBox.critical(self, tr("Error"), tr("Trainer is currently in use, please close any programs using the file and try again."))
                except Exception as e:
                    QMessageBox.critical(self, tr("Error"), tr("Failed to delete {trainer_name}:").format(trainer_name=trainerName) + f"\n{str(e)}")
                    self.show_cheats()

    def findWidgetInStatusBar(self, statusbar, widgetName):
        for widget in statusbar.children():
            if widget.objectName() == widgetName:
                return widget
        return None

    def change_path(self):
        self.downloadListBox.clear()
        self.disable_all_widgets()
        initialPath = self.downloadPathEntry.text() or os.path.expanduser("~")
        folder = QFileDialog.getExistingDirectory(self, tr("Change trainer download path"), initialPath)

        if folder:
            changedPath = os.path.normpath(os.path.join(folder, "GCM Trainers"))
            if self.downloadPathEntry.text() == changedPath:
                QMessageBox.critical(self, tr("Error"), tr("Please choose a new path."))
                self.on_message(tr("Failed to change trainer download path."), "failure")
                self.enable_all_widgets()
                return

            self.on_message(tr("Migrating existing trainers..."))
            migration_thread = PathChangeThread(self.trainerDownloadPath, changedPath, self)
            migration_thread.finished.connect(self.on_migration_finished)
            migration_thread.error.connect(self.on_migration_error)
            migration_thread.start()

        else:
            self.on_message(tr("No path selected."))
            self.enable_all_widgets()
            return

    def download_display(self, keyword):
        self.disable_download_widgets()
        self.downloadListBox.clear()
        self.downloadable = False
        self.searchable = False

        display_thread = DownloadDisplayThread(keyword, self)
        display_thread.message.connect(self.on_message, Qt.ConnectionType.BlockingQueuedConnection)
        display_thread.finished.connect(self.on_display_finished)
        display_thread.start()

    def fetch_trainer_translations(self):
        if not self.currentlyUpdatingTrans:
            self.currentlyUpdatingTrans = True
            fetch_trainer_details_thread = FetchTrainerTranslations(self)
            fetch_trainer_details_thread.message.connect(self.on_status_load)
            fetch_trainer_details_thread.update.connect(self.on_status_update)
            fetch_trainer_details_thread.finished.connect(self.on_interval_finished)
            fetch_trainer_details_thread.start()

    def fetch_gcm_data(self):
        if not self.currentlyUpdatingGCM:
            self.currentlyUpdatingGCM = True
            fetch_gcm_site_thread = FetchGCMData(self)
            fetch_gcm_site_thread.message.connect(self.on_status_load)
            fetch_gcm_site_thread.update.connect(self.on_status_update)
            fetch_gcm_site_thread.finished.connect(self.on_interval_finished)
            fetch_gcm_site_thread.start()

    def fetch_fling_data(self):
        if not self.currentlyUpdatingFling:
            self.currentlyUpdatingFling = True
            fetch_fling_data_thread = FetchFlingData(self)
            fetch_fling_data_thread.message.connect(self.on_status_load)
            fetch_fling_data_thread.update.connect(self.on_status_update, Qt.ConnectionType.BlockingQueuedConnection)
            fetch_fling_data_thread.finished.connect(self.on_interval_finished)
            fetch_fling_data_thread.start()

    def fetch_xiaoxing_data(self):
        if not self.currentlyUpdatingXiaoXing:
            self.currentlyUpdatingXiaoXing = True
            fetch_xiaoxing_site_thread = FetchXiaoXingData(self)
            fetch_xiaoxing_site_thread.message.connect(self.on_status_load)
            fetch_xiaoxing_site_thread.update.connect(self.on_status_update)
            fetch_xiaoxing_site_thread.finished.connect(self.on_interval_finished)
            fetch_xiaoxing_site_thread.start()

    def fetch_ct_data(self):
        if not self.currentlyUpdatingCT:
            self.currentlyUpdatingCT = True
            fetch_ct_site_thread = FetchCTData(self)
            fetch_ct_site_thread.message.connect(self.on_status_load)
            fetch_ct_site_thread.update.connect(self.on_status_update)
            fetch_ct_site_thread.finished.connect(self.on_interval_finished)
            fetch_ct_site_thread.start()

    def update_trainers(self, auto_check=False):
        if not self.currentlyUpdatingTrainers:
            self.currentlyUpdatingTrainers = True
            trainer_update_thread = UpdateTrainers(self.trainers, auto_check, self)
            trainer_update_thread.message.connect(self.on_status_load)
            trainer_update_thread.update.connect(self.on_status_update)
            trainer_update_thread.updateTrainer.connect(self.on_trainer_update)
            trainer_update_thread.finished.connect(self.on_interval_finished)
            trainer_update_thread.start()

    def run_pending_trainer_update(self):
        """Start the interval's trainer update once no data file is still being fetched, since it reads them."""
        dataFetchRunning = (
            self.currentlyUpdatingGCM or self.currentlyUpdatingFling or self.currentlyUpdatingXiaoXing or
            self.currentlyUpdatingCT or self.currentlyUpdatingTrans
        )
        if self.trainerUpdatePending and not dataFetchRunning:
            self.trainerUpdatePending = False
            self.update_trainers(True)

    def fetch_trainer_search_data(self):
        if settings["enableFling"]:
            self.fetch_fling_data()
        if settings["enableXiaoXing"]:
            self.fetch_xiaoxing_data()
        if settings["enableCT"]:
            self.fetch_ct_data()
        if settings["enableGCM"]:
            self.fetch_gcm_data()

    def on_main_interval(self):
        if settings["autoUpdateTranslations"]:
            self.fetch_trainer_translations()
        if settings["autoUpdateGCMData"]:
            self.fetch_gcm_data()
        if settings["autoUpdateFlingData"]:
            self.fetch_fling_data()
        if settings["autoUpdateXiaoXingData"]:
            self.fetch_xiaoxing_data()
        if settings["autoUpdateCTData"]:
            self.fetch_ct_data()
        if settings["autoUpdateGCMTrainers"] or settings["autoUpdateFlingTrainers"] or settings["autoUpdateXiaoXingTrainers"] or settings["autoUpdateCTTrainers"]:
            self.trainerUpdatePending = True
            self.run_pending_trainer_update()

    def download_trainers(self, index):
        self.enqueue_download(index, self.trainers, self.trainerDownloadPath, None)

    def on_trainer_update(self, update_entry):
        self.enqueue_download(None, None, self.trainerDownloadPath, update_entry)

    def is_ce_download(self, index, update_entry):
        trainer = update_entry
        if trainer is None and index is not None and index < len(DownloadBaseThread.trainer_urls):
            trainer = DownloadBaseThread.trainer_urls[index]

        return trainer is not None and DownloadBaseThread.is_cheat_engine_package(trainer)

    def enqueue_download(self, index, trainers, trainerDownloadPath, update_entry):
        # Cheat Engine can also be downloaded by searching for it or by a trainer update
        if self.is_ce_download(index, update_entry):
            self.downloadingCE = True

        self.downloadQueue.put((index, trainers, trainerDownloadPath, update_entry))
        if not self.currentlyDownloading:
            self.start_next_download()

    def start_next_download(self):
        if not self.downloadQueue.empty():
            self.currentlyDownloading = True
            self.disable_download_widgets()
            self.downloadListBox.clear()
            self.downloadable = False
            self.searchable = False

            index, trainers, trainerDownloadPath, update_entry = self.downloadQueue.get()
            download_thread = DownloadTrainersThread(index, trainers, trainerDownloadPath, update_entry, self)
            download_thread.message.connect(self.on_message, Qt.ConnectionType.BlockingQueuedConnection)
            download_thread.messageBox.connect(self.on_message_box)
            download_thread.ceInstalled.connect(self.on_cheat_engine_installed)
            if self.is_ce_download(index, update_entry):
                download_thread.finished.connect(self.on_cheat_engine_finished)
            download_thread.progress.connect(self.on_download_progress)
            download_thread.installed.connect(self.on_trainers_installed)
            download_thread.finished.connect(self.on_download_finished)
            download_thread.start()
        else:
            self.currentlyDownloading = False

    def on_message(self, message, type=None):
        noSelectFlags = Qt.ItemFlag.NoItemFlags

        if type == "clear":
            self.downloadListBox.clear()
            self.downloadProgressBar = None
            self.downloadProgressLabel = None
            self.downloadProgressItem = None
        elif type == "result":
            item = QListWidgetItem(message)
            self.downloadListBox.addItem(item)
        elif type == "download":
            widget = QWidget()
            widgetLayout = QVBoxLayout(widget)
            widgetLayout.setContentsMargins(4, 2, 4, 2)
            widgetLayout.setSpacing(2)
            headerLayout = QHBoxLayout()
            headerLayout.setContentsMargins(0, 0, 0, 0)
            headerLayout.setSpacing(10)
            label = QLabel(message)
            label.setTextFormat(Qt.TextFormat.PlainText)
            label.setWordWrap(True)
            headerLayout.addWidget(label)
            self.downloadProgressLabel = QLabel()
            self.downloadProgressLabel.setStyleSheet("color: gray;")
            headerLayout.addWidget(self.downloadProgressLabel)
            headerLayout.addStretch()
            widgetLayout.addLayout(headerLayout)
            self.downloadProgressBar = SegmentedProgressBar()
            widgetLayout.addWidget(self.downloadProgressBar)
            item = QListWidgetItem()
            item.setFlags(noSelectFlags)
            self.downloadListBox.addItem(item)
            self.downloadListBox.setBoundedItemWidget(item, widget)
            self.downloadProgressItem = item
        else:
            color = None
            if type == "success":
                if self.downloadProgressBar:
                    self.downloadProgressBar.setComplete()
                self.downloadProgressBar = None
                self.downloadProgressLabel = None
                self.downloadProgressItem = None
                color = QColor("green")
            elif type == "failure":
                if self.downloadProgressBar:
                    self.downloadProgressBar.setError(True)
                self.downloadProgressBar = None
                self.downloadProgressLabel = None
                self.downloadProgressItem = None
                color = QColor("red")

            item = QListWidgetItem(message)
            item.setFlags(noSelectFlags)
            item.setData(WrappedMessageDelegate.WRAP_ROLE, True)
            if color is not None:
                item.setForeground(color)
            self.downloadListBox.addItem(item)

    @staticmethod
    def format_size(num_bytes):
        for unit in ('B', 'KB', 'MB', 'GB'):
            if num_bytes < 1024:
                return f"{num_bytes:.1f} {unit}" if unit != 'B' else f"{num_bytes} {unit}"
            num_bytes /= 1024
        return f"{num_bytes:.1f} TB"

    def on_download_progress(self, segment_data):
        downloaded = sum(d for d, _ in segment_data)
        total = sum(t for _, t in segment_data)
        if self.downloadProgressLabel:
            if total > 0:
                self.downloadProgressLabel.setText(
                    f"{self.format_size(downloaded)} / {self.format_size(total)}"
                )
            else:
                self.downloadProgressLabel.setText(self.format_size(downloaded))
            if self.downloadProgressItem is not None:
                self.downloadListBox.fitItemWidgetToViewport(self.downloadProgressItem)
        if self.downloadProgressBar:
            self.downloadProgressBar.setSegmentProgress(segment_data)

    def on_message_box(self, type, title, text):
        if type == "info":
            QMessageBox.information(self, title, text)
        elif type == "error":
            QMessageBox.critical(self, title, text)

    def on_migration_error(self, error_message):
        QMessageBox.critical(self, tr("Error"), tr("Error migrating trainers: ") + error_message)
        self.on_message(tr("Failed to change trainer download path."), "failure")
        self.show_cheats()
        self.enable_all_widgets()

    def on_migration_finished(self, new_path):
        self.trainerDownloadPath = new_path
        settings["downloadPath"] = self.trainerDownloadPath
        apply_settings(settings)
        self.show_cheats()
        self.on_message(tr("Migration complete!"), "success")
        self.downloadPathEntry.setText(self.trainerDownloadPath)
        self.enable_all_widgets()

    def on_display_finished(self, status):
        # 0: success; 1: failure
        if status:
            self.downloadable = False
        else:
            self.downloadable = True

        self.searchable = True
        self.enable_download_widgets()

    def on_cheat_engine_finished(self, status):
        self.downloadingCE = False

    def on_trainers_installed(self, trainerNames):
        self.lastInstalledTrainers = trainerNames

    def on_download_finished(self, status):
        self.downloadable = False
        self.searchable = True
        self.enable_download_widgets()
        self.show_cheats()
        # Point out what just arrived, since the list is sorted and it can land anywhere
        if self.lastInstalledTrainers:
            self.installedListBox.flash_items(self.lastInstalledTrainers)
            self.lastInstalledTrainers = []
        self.currentlyDownloading = False
        self.start_next_download()

    def on_status_load(self, widgetName, message):
        statusWidget = StatusMessageWidget(widgetName, message)
        self.statusbar.addWidget(statusWidget)

    def on_status_update(self, widgetName, newMessage, state):
        target = self.findWidgetInStatusBar(self.statusbar, widgetName)
        target.update_message(newMessage, state)

    def on_interval_finished(self, widgetName):
        target = self.findWidgetInStatusBar(self.statusbar, widgetName)
        if target:
            target.deleteLater()

        if widgetName == "gcm":
            self.currentlyUpdatingGCM = False
        elif widgetName == "fling":
            self.currentlyUpdatingFling = False
        elif widgetName == "xiaoxing":
            self.currentlyUpdatingXiaoXing = False
        elif widgetName == "ct":
            self.currentlyUpdatingCT = False
        elif widgetName == "translations":
            self.currentlyUpdatingTrans = False
        elif widgetName == "appUpdate":
            self.currentlyUpdatingApp = False
        elif widgetName == "trainerUpdate":
            self.currentlyUpdatingTrainers = False

        self.run_pending_trainer_update()

    # ===========================================================================
    # Menu functions
    # ===========================================================================
    def open_settings(self):
        if self.settings_window is not None and self.settings_window.isVisible():
            self.settings_window.raise_()
            self.settings_window.activateWindow()
        else:
            self.settings_window = SettingsDialog(self)
            self.settings_window.show()

    def import_files(self):
        file_names, _ = QFileDialog.getOpenFileNames(self, tr("Select trainers you want to import"), "", "Trainer Files (*.exe *.ct *.cetrainer)")
        if file_names:
            for file_name in file_names:
                try:
                    dst = os.path.join(self.trainerDownloadPath, os.path.basename(file_name))
                    if os.path.exists(dst):
                        os.chmod(dst, stat.S_IWRITE)
                    shutil.copy(file_name, dst)
                    print("Trainer copied: ", file_name)
                except Exception as e:
                    QMessageBox.critical(self, tr("Failure"), tr("Failed to import trainer: ") + f"{file_name}\n{str(e)}")
                self.show_cheats()

            msg_box = QMessageBox(
                QMessageBox.Icon.Question,
                tr("Delete original trainers"),
                tr("Do you want to delete the original trainer files?"),
                QMessageBox.StandardButton.Yes | QMessageBox.StandardButton.No,
                self
            )

            yes_button = msg_box.button(QMessageBox.StandardButton.Yes)
            yes_button.setText(tr("Yes"))
            no_button = msg_box.button(QMessageBox.StandardButton.No)
            no_button.setText(tr("No"))
            reply = msg_box.exec()

            if reply == QMessageBox.StandardButton.Yes:
                for file_name in file_names:
                    try:
                        os.remove(file_name)
                    except Exception as e:
                        QMessageBox.critical(self, tr("Failure"), tr("Failed to delete original trainer: ") + f"{file_name}\n{str(e)}")

    def open_trainer_directory(self):
        os.startfile(self.trainerDownloadPath)

    def add_whitelist(self):
        msg_box = QMessageBox(
            QMessageBox.Icon.Question,
            tr("Administrator Access Required"),
            tr("To proceed with adding the trainer download paths to the Windows Defender whitelist, administrator rights are needed. A User Account Control (UAC) prompt will appear for permission.") +
            "\n\n" + tr("Would you like to continue?"),
            QMessageBox.StandardButton.Yes | QMessageBox.StandardButton.No,
            self
        )

        yes_button = msg_box.button(QMessageBox.StandardButton.Yes)
        yes_button.setText(tr("Yes"))
        no_button = msg_box.button(QMessageBox.StandardButton.No)
        no_button.setText(tr("No"))
        reply = msg_box.exec()

        if reply == QMessageBox.StandardButton.Yes:
            paths = [DOWNLOAD_TEMP_DIR, settings["downloadPath"]]

            try:
                subprocess.run([elevator_path, 'whitelist'] + paths, check=True, shell=True)
                QMessageBox.information(self, tr("Success"), tr("Successfully added paths to Windows Defender whitelist."))

            except subprocess.CalledProcessError:
                QMessageBox.critical(self, tr("Failure"), tr("Failed to add paths to Windows Defender whitelist."))

    def open_about(self):
        if self.about_window is not None and self.about_window.isVisible():
            self.about_window.raise_()
            self.about_window.activateWindow()
        else:
            self.about_window = AboutDialog(self)
            self.about_window.show()

    def open_trainer_management(self):
        if self.trainer_manage_window is not None and self.trainer_manage_window.isVisible():
            self.trainer_manage_window.raise_()
            self.trainer_manage_window.activateWindow()
        else:
            self.trainer_manage_window = TrainerManagementDialog(self)
            self.trainer_manage_window.show()

    def open_trainer_upload(self):
        if self.trainer_upload_window is not None and self.trainer_upload_window.isVisible():
            self.trainer_upload_window.raise_()
            self.trainer_upload_window.activateWindow()
        else:
            self.trainer_upload_window = TrainerUploadDialog(self)
            self.trainer_upload_window.show()

    def browse_all_trainers(self):
        webbrowser.open(self.allTrainersLink)


if __name__ == "__main__":
    app = QApplication(sys.argv)
    # Closing a toast while the window is in the system tray must not quit the app
    app.setQuitOnLastWindowClosed(False)

    # Load the selected font
    primary_font_path = font_config[settings["language"]]
    primary_font_id = QFontDatabase.addApplicationFont(primary_font_path)
    primary_font_families = QFontDatabase.applicationFontFamilies(primary_font_id)
    custom_font = QFont(primary_font_families[0], 10)
    custom_font.setHintingPreference(QFont.HintingPreference.PreferNoHinting)
    app.setFont(custom_font)

    mainWin = GameCheatsManager()
    mainWin.show()

    qr = mainWin.frameGeometry()
    cp = mainWin.screen().availableGeometry().center()
    qr.moveCenter(cp)
    mainWin.move(qr.topLeft())

    sys.exit(app.exec())
