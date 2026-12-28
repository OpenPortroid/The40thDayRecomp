using System;
using System.Collections.Generic;
using System.Globalization;

namespace AO40Launcher
{
    // The launcher's text in the language chosen for the game (the "language"
    // setting; auto: Windows' language when the game has it, else English, as
    // the game decides). Every string is keyed by its English: L.T("Settings")
    // is that row's text in the current language, the English itself when the
    // table has none. The text is translated where it is drawn, so a change
    // of the language shows at once.
    static class L
    {
        // en, then ru, fr, de, es, it.
        static readonly string[] Codes = { "ru", "fr", "de", "es", "it" };
        static int lang = -1; // index into Codes; -1: English

        public static string Code
        {
            get { return lang < 0 ? "en" : Codes[lang]; }
        }

        public static void Set(string setting)
        {
            string code = setting;
            if (Array.IndexOf(Codes, code) < 0 && code != "en")
            {
                code = CultureInfo.CurrentUICulture.TwoLetterISOLanguageName;
            }
            lang = Array.IndexOf(Codes, code);
        }

        public static string T(string en)
        {
            string[] row;
            if (en == null || lang < 0 || !Table.TryGetValue(en, out row))
            {
                return en;
            }
            return row[lang];
        }

        public static string F(string en, params object[] args)
        {
            return string.Format(T(en), args);
        }

        static readonly Dictionary<string, string[]> Table = Build();

        static Dictionary<string, string[]> Build()
        {
            var t = new Dictionary<string, string[]>();
            Action<string, string, string, string, string, string> a = (en, ru, fr, de, es, it) =>
                t[en] = new[] { ru, fr, de, es, it };

            // --- Title bar, main screen ---
            a("Launcher", "Лаунчер", "Lanceur", "Launcher", "Lanzador", "Launcher");
            a("Installation", "Установка", "Installation", "Installation", "Instalación", "Installazione");
            a("Settings", "Настройки", "Paramètres", "Einstellungen", "Ajustes", "Impostazioni");
            a("BACK", "НАЗАД", "RETOUR", "ZURÜCK", "ATRÁS", "INDIETRO");
            a("SETTINGS", "НАСТРОЙКИ", "PARAMÈTRES", "EINSTELLUNGEN", "AJUSTES", "IMPOSTAZIONI");
            a("EXIT", "ВЫХОД", "QUITTER", "BEENDEN", "SALIR", "ESCI");
            a("Open this website in your browser?", "Открыть этот сайт в браузере?", "Ouvrir ce site dans votre navigateur ?",
              "Diese Website im Browser öffnen?", "¿Abrir este sitio web en el navegador?", "Aprire questo sito nel browser?");
            a("PLAY", "ИГРАТЬ", "JOUER", "SPIELEN", "JUGAR", "GIOCA");
            a("Precompile shaders?", "Подготовить шейдеры?", "Précompiler les shaders ?", "Shader vorkompilieren?", "¿Precompilar sombreadores?", "Precompilare gli shader?");
            a("PRECOMPILE", "ПОДГОТОВИТЬ", "PRÉCOMPILER", "VORKOMPILIEREN", "PRECOMPILAR", "PRECOMPILA");
            a("PLAY NOW", "ИГРАТЬ СРАЗУ", "JOUER MAINTENANT", "JETZT SPIELEN", "JUGAR AHORA", "GIOCA SUBITO");
            a("Preparing shaders before the game starts can reduce stutter.",
              "Подготовка шейдеров перед запуском помогает уменьшить рывки в игре.",
              "Préparer les shaders avant de jouer peut réduire les saccades.",
              "Das Vorbereiten der Shader kann Ruckler im Spiel reduzieren.",
              "Preparar los sombreadores antes de jugar puede reducir los tirones.",
              "Preparare gli shader prima di giocare può ridurre gli scatti.");
            a("The first run may take a few minutes.",
              "Подготовка может занять несколько минут.",
              "La première préparation peut prendre quelques minutes.",
              "Die erste Vorbereitung kann einige Minuten dauern.",
              "La primera preparación puede tardar unos minutos.",
              "La prima preparazione può richiedere alcuni minuti.");
            a("INSTALL", "УСТАНОВИТЬ", "INSTALLER", "INSTALLIEREN", "INSTALAR", "INSTALLA");
            a("LOOKING FOR A HOST…", "ПОИСК ХОСТА…", "RECHERCHE D'UN HÔTE…", "SUCHE HOST…", "BUSCANDO ANFITRIÓN…", "RICERCA HOST…");
            a("Sign in with gh auth login, then retry.",
              "Войдите через gh auth login и повторите попытку.",
              "Connectez-vous avec gh auth login, puis réessayez.",
              "Melde dich mit gh auth login an und versuche es erneut.",
              "Inicia sesión con gh auth login y vuelve a intentarlo.",
              "Accedi con gh auth login e riprova.");
            a("Could not load GitHub releases. Check your connection and repository access.",
              "Не удалось загрузить релизы GitHub. Проверьте подключение и доступ к репозиторию.",
              "Impossible de charger les versions GitHub. Vérifiez votre connexion et l’accès au dépôt.",
              "GitHub-Releases konnten nicht geladen werden. Prüfe die Verbindung und den Repository-Zugriff.",
              "No se pudieron cargar las versiones de GitHub. Comprueba la conexión y el acceso al repositorio.",
              "Impossibile caricare le versioni di GitHub. Controlla la connessione e l’accesso al repository.");
            a("No compatible game build was found in GitHub releases.",
              "В релизах GitHub нет подходящей сборки игры.",
              "Aucune version compatible du jeu n’a été trouvée sur GitHub.",
              "In den GitHub-Releases wurde keine kompatible Spielversion gefunden.",
              "No se encontró una versión compatible del juego en GitHub.",
              "Nessuna versione compatibile del gioco è stata trovata su GitHub.");
            a("Game not found — click to locate ao40recomp.exe",
              "Игра не найдена — нажмите, чтобы указать ao40recomp.exe",
              "Jeu introuvable — cliquez pour indiquer ao40recomp.exe",
              "Spiel nicht gefunden — klicken, um ao40recomp.exe zu wählen",
              "Juego no encontrado — haz clic para buscar ao40recomp.exe",
              "Gioco non trovato — clicca per indicare ao40recomp.exe");
            a("Controller connected", "Геймпад подключён", "Manette connectée", "Controller verbunden", "Mando conectado", "Controller collegato");
            a("No controller", "Геймпада нет", "Pas de manette", "Kein Controller", "Sin mando", "Nessun controller");
            a("Fullscreen", "Полный экран", "Plein écran", "Vollbild", "Pantalla completa", "Schermo intero");
            a("Window {0}", "Окно {0}", "Fenêtre {0}", "Fenster {0}", "Ventana {0}", "Finestra {0}");

            // --- Updates ---
            a("{0} · up to date", "{0} · актуальная версия", "{0} · à jour", "{0} · aktuell", "{0} · actualizado", "{0} · aggiornato");
            a("{0} · update available: {1}", "{0} · доступно обновление: {1}", "{0} · mise à jour disponible : {1}",
              "{0} · Update verfügbar: {1}", "{0} · actualización disponible: {1}", "{0} · aggiornamento disponibile: {1}");
            a("UPDATE AVAILABLE", "ДОСТУПНО ОБНОВЛЕНИЕ", "MISE À JOUR DISPONIBLE", "UPDATE VERFÜGBAR", "ACTUALIZACIÓN DISPONIBLE",
              "AGGIORNAMENTO DISPONIBILE");
            a("Version {0} is out, you have {1}. Update now?",
              "Вышла версия {0}, у вас {1}. Обновить сейчас?",
              "La version {0} est sortie, vous avez la {1}. Mettre à jour maintenant ?",
              "Version {0} ist erschienen, Sie haben {1}. Jetzt aktualisieren?",
              "Ya está disponible la versión {0}; tienes la {1}. ¿Actualizar ahora?",
              "È uscita la versione {0}, hai la {1}. Aggiornare ora?");
            a("The launcher downloads and installs it by itself. Your game files, settings and saves are kept.",
              "Лаунчер сам скачает и установит её. Файлы игры, настройки и сохранения останутся.",
              "Le lanceur la télécharge et l'installe lui-même. Fichiers du jeu, paramètres et sauvegardes sont conservés.",
              "Der Launcher lädt und installiert sie selbst. Spieldateien, Einstellungen und Spielstände bleiben erhalten.",
              "El lanzador la descarga e instala solo. Se conservan los archivos del juego, los ajustes y las partidas.",
              "Il launcher la scarica e la installa da solo. File del gioco, impostazioni e salvataggi restano.");
            a("UPDATE", "ОБНОВИТЬ", "METTRE À JOUR", "AKTUALISIEREN", "ACTUALIZAR", "AGGIORNA");
            a("WHAT'S NEW", "ЧТО НОВОГО", "NOUVEAUTÉS", "NEUERUNGEN", "NOVEDADES", "NOVITÀ");
            a("PATCH NOTES", "СПИСОК ИЗМЕНЕНИЙ", "NOTES DE VERSION", "VERSIONSHINWEISE", "NOTAS DE VERSIÓN", "NOTE DI RILASCIO");
            a("CLOSE","ЗАКРЫТЬ", "FERMER", "SCHLIESSEN", "CERRAR", "CHIUDI");
            a("LATER","ПОЗЖЕ", "PLUS TARD", "SPÄTER", "MÁS TARDE", "PIÙ TARDI");
            a("RETRY", "ПОВТОРИТЬ", "RÉESSAYER", "WIEDERHOLEN", "REINTENTAR", "RIPROVA");
            a("UPDATING TO {0}", "ОБНОВЛЕНИЕ ДО {0}", "MISE À JOUR VERS {0}", "UPDATE AUF {0}", "ACTUALIZANDO A {0}", "AGGIORNAMENTO A {0}");
            a("Downloading: {0:0.0} of {1:0.0} MB", "Загрузка: {0:0.0} из {1:0.0} МБ", "Téléchargement : {0:0.0} sur {1:0.0} Mo",
              "Download: {0:0.0} von {1:0.0} MB", "Descargando: {0:0.0} de {1:0.0} MB", "Download: {0:0.0} di {1:0.0} MB");
            a("Downloading: {0:0.0} MB", "Загрузка: {0:0.0} МБ", "Téléchargement : {0:0.0} Mo", "Download: {0:0.0} MB",
              "Descargando: {0:0.0} MB", "Download: {0:0.0} MB");
            a("Installing: {0:0}%", "Установка: {0:0}%", "Installation : {0:0} %", "Installation: {0:0} %", "Instalando: {0:0} %",
              "Installazione: {0:0}%");
            a("The launcher restarts by itself when the update is installed.",
              "Когда обновление установится, лаунчер перезапустится сам.",
              "Le lanceur redémarre de lui-même une fois la mise à jour installée.",
              "Der Launcher startet nach der Installation von selbst neu.",
              "El lanzador se reinicia solo cuando la actualización esté instalada.",
              "Il launcher si riavvia da solo a installazione completata.");
            a("Do not close the launcher.", "Не закрывайте лаунчер.", "Ne fermez pas le lanceur.", "Schließen Sie den Launcher nicht.",
              "No cierres el lanzador.", "Non chiudere il launcher.");
            a("UPDATE FAILED", "ОБНОВЛЕНИЕ НЕ УДАЛОСЬ", "ÉCHEC DE LA MISE À JOUR", "UPDATE FEHLGESCHLAGEN", "LA ACTUALIZACIÓN FALLÓ",
              "AGGIORNAMENTO NON RIUSCITO");
            a("Try again, or download the archive from GitHub and extract it over this folder.",
              "Попробуйте ещё раз или скачайте архив с GitHub и распакуйте поверх этой папки.",
              "Réessayez, ou téléchargez l'archive sur GitHub et extrayez-la par-dessus ce dossier.",
              "Erneut versuchen oder das Archiv von GitHub laden und über diesen Ordner entpacken.",
              "Inténtalo de nuevo o descarga el archivo de GitHub y extráelo sobre esta carpeta.",
              "Riprova, oppure scarica l'archivio da GitHub ed estrailo sopra questa cartella.");
            a("Close the game first.", "Сначала закройте игру.", "Fermez d'abord le jeu.", "Schließen Sie zuerst das Spiel.",
              "Cierra primero el juego.", "Chiudi prima il gioco.");
            a("Could not load the release notes", "Не удалось загрузить список изменений", "Impossible de charger les notes de version",
              "Die Versionshinweise konnten nicht geladen werden", "No se pudieron cargar las notas de la versión",
              "Impossibile caricare le note di rilascio");
            a("This release has no notes", "У этой версии нет описания", "Cette version n'a pas de notes", "Diese Version hat keine Hinweise",
              "Esta versión no tiene notas", "Questa versione non ha note");
            a("Update cancelled","Обновление отменено", "Mise à jour annulée", "Update abgebrochen", "Actualización cancelada",
              "Aggiornamento annullato");
            a("Updated to {0}. Start the launcher again: {1}", "Обновлено до {0}. Запустите лаунчер заново: {1}",
              "Mis à jour vers {0}. Relancez le lanceur : {1}", "Auf {0} aktualisiert. Starten Sie den Launcher neu: {1}",
              "Actualizado a {0}. Vuelve a abrir el lanzador: {1}", "Aggiornato a {0}. Riavvia il launcher: {1}");
            a("The launcher could not update itself to {0}", "Лаунчер не смог обновиться до {0}", "Le lanceur n'a pas pu se mettre à jour vers {0}",
              "Der Launcher konnte sich nicht auf {0} aktualisieren", "El lanzador no pudo actualizarse a {0}", "Il launcher non è riuscito ad aggiornarsi a {0}");
            a("Launcher {0}", "Лаунчер {0}", "Lanceur {0}", "Launcher {0}", "Lanzador {0}", "Launcher {0}");
            a("! Game {0} available", "! Доступна игра {0}", "! Jeu {0} disponible", "! Spiel {0} verfügbar", "! Juego {0} disponible",
              "! Gioco {0} disponibile");
            a("! {0} · new: {1}", "! {0} · новая: {1}", "! {0} · nouvelle : {1}", "! {0} · neu: {1}", "! {0} · nueva: {1}", "! {0} · nuova: {1}");
            a("! {0} is out", "! вышла {0}", "! {0} est sortie", "! {0} ist erschienen", "! ya salió la {0}", "! è uscita la {0}");
            a("The launcher's folder is read-only. Move the game to a folder you can write to.",
              "Папка лаунчера доступна только для чтения. Перенесите игру в папку, куда можно записывать.",
              "Le dossier du lanceur est en lecture seule. Déplacez le jeu dans un dossier modifiable.",
              "Der Ordner des Launchers ist schreibgeschützt. Verschieben Sie das Spiel in einen beschreibbaren Ordner.",
              "La carpeta del lanzador es de solo lectura. Mueve el juego a una carpeta donde se pueda escribir.",
              "La cartella del launcher è di sola lettura. Sposta il gioco in una cartella scrivibile.");
            a("Game updated to {0}", "Игра обновлена до {0}", "Jeu mis à jour vers {0}", "Spiel auf {0} aktualisiert", "Juego actualizado a {0}",
              "Gioco aggiornato a {0}");
            a("UPDATING THE LAUNCHER TO {0}", "ОБНОВЛЕНИЕ ЛАУНЧЕРА ДО {0}", "MISE À JOUR DU LANCEUR VERS {0}", "LAUNCHER-UPDATE AUF {0}",
              "ACTUALIZANDO EL LANZADOR A {0}", "AGGIORNAMENTO DEL LAUNCHER A {0}");
            a("DOWNLOAD THE GAME", "СКАЧАЙТЕ ИГРУ", "TÉLÉCHARGER LE JEU", "SPIEL HERUNTERLADEN", "DESCARGAR EL JUEGO", "SCARICA IL GIOCO");
            a("DOWNLOAD", "СКАЧАТЬ", "TÉLÉCHARGER", "HERUNTERLADEN", "DESCARGAR", "SCARICA");
            a("Try again, or go on with this launcher for now: it updates on the next start.",
              "Попробуйте ещё раз или продолжите с этим лаунчером: он обновится при следующем запуске.",
              "Réessayez, ou continuez avec ce lanceur : il se mettra à jour au prochain démarrage.",
              "Erneut versuchen oder mit diesem Launcher weitermachen: Er aktualisiert sich beim nächsten Start.",
              "Inténtalo de nuevo o sigue con este lanzador: se actualizará en el próximo inicio.",
              "Riprova, oppure continua con questo launcher: si aggiornerà al prossimo avvio.");
            a("The game program is not downloaded yet. Download {0}?", "Программа игры ещё не скачана. Скачать {0}?",
              "Le programme du jeu n'est pas encore téléchargé. Télécharger {0} ?", "Das Spielprogramm ist noch nicht heruntergeladen. {0} herunterladen?",
              "El programa del juego aún no está descargado. ¿Descargar {0}?", "Il programma del gioco non è ancora scaricato. Scaricare {0}?");
            a("Version {0} is out. Update now?", "Вышла версия {0}. Обновить сейчас?", "La version {0} est sortie. Mettre à jour maintenant ?",
              "Version {0} ist erschienen. Jetzt aktualisieren?", "Ya está disponible la versión {0}. ¿Actualizar ahora?",
              "È uscita la versione {0}. Aggiornare ora?");
            a("The launcher downloads and installs it by itself.", "Лаунчер сам скачает и установит её.",
              "Le lanceur le télécharge et l'installe lui-même.", "Der Launcher lädt und installiert es selbst.",
              "El lanzador lo descarga e instala solo.", "Il launcher lo scarica e lo installa da solo.");
            a("Settings and saves are kept. After LATER the launcher stops asking; the ! by the version stays until you update.",
              "Настройки и сохранения останутся. После «Позже» лаунчер больше не спросит, а ! у версии останется до обновления.",
              "Paramètres et sauvegardes sont conservés. Après PLUS TARD, le lanceur ne demande plus ; le ! près de la version reste jusqu'à la mise à jour.",
              "Einstellungen und Spielstände bleiben. Nach SPÄTER fragt der Launcher nicht mehr; das ! an der Version bleibt bis zum Update.",
              "Se conservan los ajustes y las partidas. Tras MÁS TARDE el lanzador no vuelve a preguntar; el ! junto a la versión se queda hasta actualizar.",
              "Impostazioni e salvataggi restano. Dopo PIÙ TARDI il launcher non chiede più; il ! accanto alla versione resta fino all'aggiornamento.");
            a("Could not open the browser: {0}", "Не удалось открыть браузер: {0}", "Impossible d'ouvrir le navigateur : {0}",
              "Browser konnte nicht geöffnet werden: {0}", "No se pudo abrir el navegador: {0}", "Impossibile aprire il browser: {0}");

            // --- Settings: tabs, hints, common values ---
            a("SOUND", "ЗВУК", "SON", "TON", "SONIDO", "AUDIO");
            a("Anisotropic filtering", "Анизотропная фильтрация", "Filtrage anisotrope", "Anisotrope Filterung", "Filtrado anisotrópico", "Filtro anisotropico");
            a("Sharpening", "Резкость", "Netteté", "Schärfe", "Nitidez", "Nitidezza");
            a("Output brightness", "Яркость вывода", "Luminosité de l’image", "Bildhelligkeit", "Brillo de la imagen", "Luminosità dell’immagine");
            a("Contrast", "Контраст", "Contraste", "Kontrast", "Contraste", "Contrasto");
            a("Colour saturation", "Насыщенность", "Saturation", "Sättigung", "Saturación", "Saturazione");
            a("Anti-aliasing", "Сглаживание", "Anticrénelage", "Kantenglättung", "Suavizado de bordes", "Antialiasing");
            a("Ambient occlusion", "Затенение (AO)", "Occlusion ambiante", "Umgebungsverdeckung", "Oclusión ambiental", "Occlusione ambientale");
            a("Depth of field", "Глубина резкости", "Profondeur de champ", "Tiefenschärfe", "Profundidad de campo", "Profondità di campo");
            a("Motion blur", "Размытие в движении", "Flou de mouvement", "Bewegungsunschärfe", "Desenfoque de movimiento", "Sfocatura movimento");
            a("Field of view", "Поле зрения", "Champ de vision", "Sichtfeld", "Campo de visión", "Campo visivo");
            a("NORMAL", "ОБЫЧНОЕ", "NORMAL", "NORMAL", "NORMAL", "NORMALE");
            a("STRONG", "СИЛЬНОЕ", "FORT", "STARK", "INTENSA", "INTENSA");
            a("Volume", "Громкость", "Volume", "Lautstärke", "Volumen", "Volume");
            a("Mute", "Без звука", "Couper le son", "Stumm", "Silenciar", "Disattiva audio");
            a("Mute in the background", "Без звука в фоне", "Couper le son en arrière-plan", "Im Hintergrund stumm", "Silenciar en segundo plano", "Disattiva audio in background");
            a("Speech", "Речь", "Dialogues", "Dialoge", "Diálogos", "Dialoghi");
            a("Sound effects", "Звуковые эффекты", "Effets sonores", "Soundeffekte", "Efectos de sonido", "Effetti sonori");
            a("Music", "Музыка", "Musique", "Musik", "Música", "Musica");
            a("Subtitles", "Субтитры", "Sous-titres", "Untertitel", "Subtítulos", "Sottotitoli");
            a("Subtitle language", "Язык субтитров", "Langue des sous-titres", "Untertitelsprache", "Idioma de subtítulos", "Lingua dei sottotitoli");
            a("Subtitle size", "Размер субтитров", "Taille des sous-titres", "Untertitelgröße", "Tamaño de subtítulos", "Dimensione dei sottotitoli");
            a("SMALL", "МАЛЕНЬКИЕ", "PETITS", "KLEIN", "PEQUEÑOS", "PICCOLI");
            a("MEDIUM", "СРЕДНИЕ", "MOYENS", "MITTEL", "MEDIANOS", "MEDI");
            a("LARGE", "БОЛЬШИЕ", "GRANDS", "GROSS", "GRANDES", "GRANDI");
            a("Keyboard prompts", "Подсказки клавиш", "Indications du clavier", "Tastenhinweise", "Indicaciones del teclado", "Indicazioni della tastiera");
            a("Achievement notices", "Уведомления о достижениях", "Notifications de succès", "Erfolgsbenachrichtigungen", "Avisos de logros", "Notifiche dei traguardi");
            a("Notice sound", "Звук уведомления", "Son de notification", "Benachrichtigungston", "Sonido de aviso", "Suono di notifica");
            a("DLC chapters after Chapter 5", "Главы DLC после главы 5", "Chapitres DLC après le chapitre 5", "DLC-Kapitel nach Kapitel 5", "Capítulos DLC tras el capítulo 5", "Capitoli DLC dopo il capitolo 5");
            a("DLC conflicts with the main story and breaks its continuity. Online, both players must have DLC and enable this option.", "Главы DLC противоречат сюжету и нарушают логику повествования. В сети обоим игрокам нужны DLC и включённая опция.", "Ces chapitres contredisent le récit principal et en brisent la logique. En ligne, les deux joueurs doivent avoir le DLC et activer cette option.", "Die DLC-Kapitel widersprechen der Haupthandlung und stören die Erzähllogik. Online müssen beide Spieler den DLC besitzen und diese Option aktivieren.", "Estos capítulos contradicen la historia principal y rompen la lógica narrativa. En línea, ambos jugadores deben tener el DLC y activar esta opción.", "Questi capitoli contraddicono la storia principale e spezzano la logica narrativa. Online entrambi i giocatori devono avere il DLC e attivare questa opzione.");
            a("Skip cutscenes automatically", "Автоматически пропускать ролики", "Passer automatiquement les cinématiques", "Zwischensequenzen automatisch überspringen", "Saltar cinemáticas automáticamente", "Salta automaticamente i filmati");
            a("Toggle aim", "Прицел по нажатию", "Visée à bascule", "Zielen umschalten", "Alternar apuntado", "Mira a interruttore");
            a("Smooth camera on the run", "Плавная камера на бегу", "Caméra fluide en sprint", "Glatte Kamera beim Sprinten", "Cámara suave al esprintar", "Telecamera fluida in corsa");
            a("Camera shake", "Тряска камеры", "Tremblement de la caméra", "Kamerawackeln", "Vibración de cámara", "Tremolio della telecamera");
            a("Keeps textures sharp at an angle.", "Сохраняет чёткость текстур под углом.", "Keeps textures sharp at an angle.", "Keeps textures sharp at an angle.", "Keeps textures sharp at an angle.", "Keeps textures sharp at an angle.");
            a("Sharpens the finished picture.", "Повышает резкость итогового изображения.", "Sharpens the finished picture.", "Sharpens the finished picture.", "Sharpens the finished picture.", "Sharpens the finished picture.");
            a("Adjusts the brightness of the finished picture.", "Меняет яркость итогового изображения.", "Adjusts the brightness of the finished picture.", "Adjusts the brightness of the finished picture.", "Adjusts the brightness of the finished picture.", "Adjusts the brightness of the finished picture.");
            a("Adjusts the difference between dark and light.", "Меняет разницу между тёмными и светлыми участками.", "Adjusts the difference between dark and light.", "Adjusts the difference between dark and light.", "Adjusts the difference between dark and light.", "Adjusts the difference between dark and light.");
            a("Adjusts the strength of colours.", "Меняет насыщенность цветов.", "Adjusts the strength of colours.", "Adjusts the strength of colours.", "Adjusts the strength of colours.", "Adjusts the strength of colours.");
            a("Smooths jagged edges.", "Сглаживает ступеньки на краях объектов.", "Smooths jagged edges.", "Smooths jagged edges.", "Smooths jagged edges.", "Smooths jagged edges.");
            a("Adds shadows where objects meet.", "Добавляет тени в местах соприкосновения объектов.", "Adds shadows where objects meet.", "Adds shadows where objects meet.", "Adds shadows where objects meet.", "Adds shadows where objects meet.");
            a("Blurs parts of the scene outside the focal plane.", "Размывает участки сцены вне фокуса.", "Blurs parts of the scene outside the focal plane.", "Blurs parts of the scene outside the focal plane.", "Blurs parts of the scene outside the focal plane.", "Blurs parts of the scene outside the focal plane.");
            a("Adjusts blur during fast camera movement.", "Меняет силу размытия при быстром движении камеры.", "Adjusts blur during fast camera movement.", "Adjusts blur during fast camera movement.", "Adjusts blur during fast camera movement.", "Adjusts blur during fast camera movement.");
            a("Horizontal field of view on foot. The game's default is 70.", "Горизонтальный угол обзора пешком. В игре по умолчанию 70.", "Horizontal field of view on foot. The game's default is 70.", "Horizontal field of view on foot. The game's default is 70.", "Horizontal field of view on foot. The game's default is 70.", "Horizontal field of view on foot. The game's default is 70.");
            a("Adjusts the overall game volume.", "Меняет общую громкость игры.", "Adjusts the overall game volume.", "Adjusts the overall game volume.", "Adjusts the overall game volume.", "Adjusts the overall game volume.");
            a("Turns off the game's sound.", "Полностью выключает звук игры.", "Turns off the game's sound.", "Turns off the game's sound.", "Turns off the game's sound.", "Turns off the game's sound.");
            a("Mutes the game when its window loses focus.", "Выключает звук игры, когда её окно теряет фокус.", "Mutes the game when its window loses focus.", "Mutes the game when its window loses focus.", "Mutes the game when its window loses focus.", "Mutes the game when its window loses focus.");
            a("Adjusts dialogue volume.", "Меняет громкость диалогов.", "Adjusts dialogue volume.", "Adjusts dialogue volume.", "Adjusts dialogue volume.", "Adjusts dialogue volume.");
            a("Adjusts sound effects and menu volume.", "Меняет громкость эффектов и меню.", "Adjusts sound effects and menu volume.", "Adjusts sound effects and menu volume.", "Adjusts sound effects and menu volume.", "Adjusts sound effects and menu volume.");
            a("Adjusts music volume.", "Меняет громкость музыки.", "Adjusts music volume.", "Adjusts music volume.", "Adjusts music volume.", "Adjusts music volume.");
            a("Shows subtitles for dialogue.", "Показывает субтитры к репликам.", "Shows subtitles for dialogue.", "Shows subtitles for dialogue.", "Shows subtitles for dialogue.", "Shows subtitles for dialogue.");
            a("Auto follows Windows' language.", "«Авто» использует язык Windows.", "Auto follows Windows' language.", "Auto follows Windows' language.", "Auto follows Windows' language.", "Auto follows Windows' language.");
            a("Adjusts subtitle text size.", "Меняет размер текста субтитров.", "Adjusts subtitle text size.", "Adjusts subtitle text size.", "Adjusts subtitle text size.", "Adjusts subtitle text size.");
            a("Shows keyboard prompts when using keyboard and mouse.", "Показывает подсказки клавиш при игре с клавиатуры и мыши.", "Shows keyboard prompts when using keyboard and mouse.", "Shows keyboard prompts when using keyboard and mouse.", "Shows keyboard prompts when using keyboard and mouse.", "Shows keyboard prompts when using keyboard and mouse.");
            a("Shows a notice when an achievement unlocks.", "Показывает уведомление при открытии достижения.", "Shows a notice when an achievement unlocks.", "Shows a notice when an achievement unlocks.", "Shows a notice when an achievement unlocks.", "Shows a notice when an achievement unlocks.");
            a("Adjusts the achievement notification volume.", "Меняет громкость звука уведомлений о достижениях.", "Adjusts the achievement notification volume.", "Adjusts the achievement notification volume.", "Adjusts the achievement notification volume.", "Adjusts the achievement notification volume.");
            a("Skips skippable cutscenes automatically.", "Автоматически пропускает ролики, для которых доступен пропуск.", "Skips skippable cutscenes automatically.", "Skips skippable cutscenes automatically.", "Skips skippable cutscenes automatically.", "Skips skippable cutscenes automatically.");
            a("Press once to aim and again to stop aiming.", "Первое нажатие включает прицеливание, повторное выключает.", "Press once to aim and again to stop aiming.", "Press once to aim and again to stop aiming.", "Press once to aim and again to stop aiming.", "Press once to aim and again to stop aiming.");
            a("Smooths camera turns while sprinting.", "Сглаживает повороты камеры на бегу.", "Smooths camera turns while sprinting.", "Smooths camera turns while sprinting.", "Smooths camera turns while sprinting.", "Smooths camera turns while sprinting.");
            a("Adjusts camera shake. Online co-op uses 50%.", "Меняет силу тряски камеры. В онлайн-коопе всегда 50%.", "Adjusts camera shake. Online co-op uses 50%.", "Adjusts camera shake. Online co-op uses 50%.", "Adjusts camera shake. Online co-op uses 50%.", "Adjusts camera shake. Online co-op uses 50%.");
            a("GRAPHICS", "ГРАФИКА", "GRAPHISMES", "GRAFIK", "GRÁFICOS", "GRAFICA");
            a("CONTROLS", "УПРАВЛЕНИЕ", "COMMANDES", "STEUERUNG", "CONTROLES", "COMANDI");
            a("NETWORK", "СЕТЬ", "RÉSEAU", "NETZWERK", "RED", "RETE");
            a("MOUSE", "МЫШЬ", "SOURIS", "MAUS", "RATÓN", "MOUSE");
            a("GAMEPLAY", "ИГРОВОЙ ПРОЦЕСС", "JOUABILITÉ", "SPIELABLAUF", "JUGABILIDAD", "GIOCABILITÀ");
            a("Enable logging", "Записывать логи", "Activer les journaux", "Protokollierung aktivieren", "Activar los registros", "Attiva i registri");
            a("Write game logs to files.", "Сохранять логи игры в файлы.", "Enregistrer les journaux du jeu dans des fichiers.", "Spielprotokolle in Dateien speichern.", "Guarda los registros del juego en archivos.", "Salva i registri di gioco su file.");
            a("ADVANCED", "ДОПОЛНИТЕЛЬНО", "AVANCÉ", "ERWEITERT", "AVANZADO", "AVANZATE");
            a("Tabs", "Вкладки", "Onglets", "Tabs", "Pestañas", "Schede");
            a("DISPLAY", "ЭКРАН", "AFFICHAGE", "ANZEIGE", "PANTALLA", "SCHERMO");
            a("GAME", "ИГРА", "JEU", "SPIEL", "JUEGO", "GIOCO");
            a("VERSION AND FILES", "ВЕРСИЯ И ФАЙЛЫ", "VERSION ET FICHIERS", "VERSION UND DATEIEN", "VERSIÓN Y ARCHIVOS", "VERSIONE E FILE");
            a("Versions", "Версии", "Versions", "Versionen", "Versiones", "Versioni");
            a("Game folder", "Папка игры", "Dossier du jeu", "Spielordner", "Carpeta del juego", "Cartella del gioco");
            a("{0} · {1} free", "{0} · свободно {1}", "{0} · {1} libres", "{0} · {1} frei", "{0} · {1} libres", "{0} · {1} liberi");
            a("next to the game program (not found yet)", "рядом с программой игры (пока не найдена)",
              "à côté du programme du jeu (pas encore trouvé)", "neben dem Spielprogramm (noch nicht gefunden)",
              "junto al programa del juego (aún no encontrado)", "accanto al programma del gioco (non ancora trovato)");
            a("Choose a folder for the game", "Выберите папку для игры", "Choisissez un dossier pour le jeu", "Ordner für das Spiel wählen",
              "Elige una carpeta para el juego", "Scegli una cartella per il gioco");
            a("The game is already installed in this folder", "В этой папке игра уже установлена", "Le jeu est déjà installé dans ce dossier",
              "Das Spiel ist in diesem Ordner bereits installiert", "El juego ya está instalado en esta carpeta", "Il gioco è già installato in questa cartella");
            a("YOUR OWN COPY OF THE GAME", "ИЗ ВАШЕЙ КОПИИ ИГРЫ", "DEPUIS VOTRE COPIE DU JEU", "AUS DEINER EIGENEN KOPIE",
              "DESDE TU COPIA DEL JUEGO", "DALLA TUA COPIA DEL GIOCO");
            a("DROP FILES HERE", "ПЕРЕТАЩИТЕ ФАЙЛЫ СЮДА", "DÉPOSEZ LES FICHIERS ICI", "DATEIEN HIERHER ZIEHEN", "SUELTA LOS ARCHIVOS AQUÍ",
              "TRASCINA I FILE QUI");
            a(".iso, a game folder, packages", ".iso, папка игры, пакеты", ".iso, dossier du jeu, paquets", ".iso, Spielordner, Pakete",
              ".iso, carpeta del juego, paquetes", ".iso, cartella del gioco, pacchetti");
            a("OPTIONAL", "НЕОБЯЗАТЕЛЬНО", "FACULTATIF", "OPTIONAL", "OPCIONAL", "FACOLTATIVO");
            a("INSTALLING", "УСТАНОВКА", "INSTALLATION", "INSTALLATION", "INSTALANDO", "INSTALLAZIONE");
            a("{0} needed · {1} free on {2}", "Нужно {0} · свободно {1} на {2}", "{0} nécessaires · {1} libres sur {2}",
              "{0} benötigt · {1} frei auf {2}", "Se necesitan {0} · {1} libres en {2}", "Servono {0} · {1} liberi su {2}");
            a("Choose the game and Title Update 3 to install", "Выберите игру и Title Update 3, чтобы установить",
              "Choisissez le jeu et la Title Update 3 pour installer", "Wähle das Spiel und Title Update 3 zum Installieren",
              "Elige el juego y la Title Update 3 para instalar", "Scegli il gioco e la Title Update 3 per installare");
            a("Where the game's files go (about 8 GB): by default the assets folder next to the launcher, or any folder on any drive. " +
              "A folder with the game already installed can be chosen too. Once the game is installed there, OPEN shows it.",
              "Куда положить файлы игры (около 8 ГБ): по умолчанию папка assets рядом с лаунчером, либо любая папка на любом диске. " +
              "Можно выбрать и папку, где игра уже установлена. Когда игра установлена, ОТКРЫТЬ покажет папку.",
              "Où vont les fichiers du jeu (environ 8 Go) : par défaut le dossier assets à côté du lanceur, ou n'importe quel dossier sur n'importe quel disque. " +
              "Un dossier où le jeu est déjà installé convient aussi. Une fois le jeu installé, OUVRIR l'affiche.",
              "Wohin die Spieldateien kommen (etwa 8 GB): standardmäßig der Ordner assets neben dem Launcher, oder ein beliebiger Ordner auf einem beliebigen Laufwerk. " +
              "Auch ein Ordner mit bereits installiertem Spiel geht. Ist das Spiel dort installiert, zeigt ÖFFNEN ihn.",
              "Dónde van los archivos del juego (unos 8 GB): por defecto la carpeta assets junto al lanzador, o cualquier carpeta en cualquier disco. " +
              "También vale una carpeta con el juego ya instalado. Una vez instalado, ABRIR la muestra.",
              "Dove vanno i file del gioco (circa 8 GB): di default la cartella assets accanto al launcher, o qualsiasi cartella su qualsiasi disco. " +
              "Va bene anche una cartella con il gioco già installato. Una volta installato, APRI la mostra.");
            a("COMMUNITY", "СООБЩЕСТВО", "COMMUNAUTÉ", "COMMUNITY", "COMUNIDAD", "COMMUNITY");
            a("SOURCE CODE", "ИСХОДНИКИ", "CODE SOURCE", "QUELLCODE", "CÓDIGO FUENTE", "CODICE SORGENTE");
            a("Version", "Версия", "Version", "Version", "Versión", "Versione");
            a("Default: {0}", "Стандартно: {0}", "Par défaut : {0}", "Standard: {0}", "Predeterminado: {0}", "Predefinito: {0}");
            a("BACK", "НАЗАД", "RETOUR", "ZURÜCK", "ATRÁS", "INDIETRO");
            a("Exit", "Выход", "Quitter", "Beenden", "Salir", "Esci");
            a("LAUNCHER SETTINGS", "НАСТРОЙКИ ЛАУНЧЕРА", "PARAMÈTRES DU LANCEUR", "LAUNCHER-EINSTELLUNGEN", "AJUSTES DEL LANZADOR", "IMPOSTAZIONI DEL LAUNCHER");
            a("{0} OF {1} UNLOCKED", "ПОЛУЧЕНО {0} ИЗ {1}", "{0} SUR {1} DÉBLOQUÉS", "{0} VON {1} FREIGESCHALTET", "{0} DE {1} DESBLOQUEADOS", "{0} DI {1} SBLOCCATI");
            a("Select", "Выбрать", "Choisir", "Auswählen", "Elegir", "Seleziona");
            a("Back", "Назад", "Retour", "Zurück", "Atrás", "Indietro");
            a("OFF", "ВЫКЛ", "DÉSACTIVÉ", "AUS", "DESACTIVADO", "DISATTIVATO");
            a("ON", "ВКЛ", "ACTIVÉ", "AN", "ACTIVADO", "ATTIVATO");
            a("NO", "НЕТ", "NON", "NEIN", "NO", "NO");
            a("YES", "ДА", "OUI", "JA", "SÍ", "SÌ");
            a("AUTO", "АВТО", "AUTO", "AUTO", "AUTO", "AUTO");
            a("auto", "авто", "auto", "auto", "auto", "auto");
            a(" ms", " мс", " ms", " ms", " ms", " ms");
            a(" GB", " ГБ", " Go", " GB", " GB", " GB");
            a(" MB", " МБ", " Mo", " MB", " MB", " MB");

            // --- Graphics ---
            a("Language", "Язык", "Langue", "Sprache", "Idioma", "Lingua");
            a("Display mode", "Режим экрана", "Mode d'affichage", "Anzeigemodus", "Modo de pantalla", "Modalità schermo");
            a("FULLSCREEN", "ПОЛНЫЙ ЭКРАН", "PLEIN ÉCRAN", "VOLLBILD", "PANTALLA COMPLETA", "SCHERMO INTERO");
            a("WINDOWED", "В ОКНЕ", "FENÊTRÉ", "FENSTER", "VENTANA", "FINESTRA");
            a("Fullscreen is a borderless window covering the monitor; the desktop mode is not switched. " +
              "A 16:9 picture is letterboxed with black bars.",
              "Полный экран — окно без рамки на весь монитор, режим рабочего стола не переключается. " +
              "Картинка 16:9 дополняется чёрными полосами.",
              "Le plein écran est une fenêtre sans bordure qui couvre le moniteur ; la résolution du bureau ne change " +
              "pas. Une image 16:9 est complétée par des bandes noires.",
              "Vollbild ist ein randloses Fenster über den ganzen Monitor; der Desktopmodus wird nicht umgeschaltet. " +
              "Ein 16:9-Bild bekommt schwarze Balken.",
              "La pantalla completa es una ventana sin bordes que cubre el monitor; el modo del escritorio no cambia. " +
              "Una imagen 16:9 se completa con franjas negras.",
              "Lo schermo intero è una finestra senza bordi che copre il monitor; la modalità del desktop non cambia. " +
              "Un'immagine 16:9 viene completata con bande nere.");
            a("Window size", "Размер окна", "Taille de la fenêtre", "Fenstergröße", "Tamaño de ventana", "Dimensioni finestra");
            a("Window size in screen pixels (windowed mode only). " +
              "The game shrinks a window that does not fit the monitor's work area.",
              "Размер окна в пикселях экрана (только в оконном режиме). Окно, которое не помещается в рабочую " +
              "область монитора, игра уменьшит.",
              "Taille de la fenêtre en pixels d'écran (mode fenêtré uniquement). Le jeu réduit une fenêtre qui ne " +
              "tient pas dans la zone de travail du moniteur.",
              "Fenstergröße in Bildschirmpixeln (nur im Fenstermodus). Ein Fenster, das nicht in den Arbeitsbereich " +
              "des Monitors passt, verkleinert das Spiel.",
              "Tamaño de la ventana en píxeles de pantalla (solo en modo ventana). El juego reduce una ventana que no " +
              "cabe en el área de trabajo del monitor.",
              "Dimensioni della finestra in pixel dello schermo (solo in modalità finestra). Il gioco riduce una " +
              "finestra che non entra nell'area di lavoro del monitor.");
            a("Monitor", "Монитор", "Moniteur", "Monitor", "Monitor", "Monitor");
            a("PRIMARY", "ОСНОВНОЙ", "PRINCIPAL", "PRIMÄR", "PRINCIPAL", "PRINCIPALE");
            a(" (primary)", " (основной)", " (principal)", " (primär)", " (principal)", " (principale)");
            a("Which monitor the game opens on.", "На каком мониторе открывается игра.", "Le moniteur sur lequel le jeu s'ouvre.",
              "Auf welchem Monitor das Spiel startet.", "En qué monitor se abre el juego.", "Su quale monitor si apre il gioco.");
            a("Aspect ratio", "Соотношение сторон", "Format d'image", "Seitenverhältnis", "Relación de aspecto", "Proporzioni");
            a("Shape of the picture. Auto follows the window (the monitor in fullscreen), " +
              "with no black bars. 16:9 is what the console had.",
              "Форма картинки. Авто — по окну (в полноэкранном режиме — по монитору), без чёрных полос. " +
              "16:9 — как на консоли.",
              "Forme de l'image. Auto suit la fenêtre (le moniteur en plein écran), sans bandes noires. " +
              "16:9 est le format de la console.",
              "Form des Bildes. Auto folgt dem Fenster (im Vollbild dem Monitor), ohne schwarze Balken. " +
              "16:9 hatte die Konsole.",
              "Forma de la imagen. Auto sigue la ventana (el monitor en pantalla completa), sin franjas negras. " +
              "16:9 es lo que tenía la consola.",
              "Forma dell'immagine. Auto segue la finestra (il monitor a schermo intero), senza bande nere. " +
              "16:9 è quello della console.");
            a("Render resolution", "Разрешение рендера", "Résolution de rendu", "Renderauflösung", "Resolución de renderizado",
              "Risoluzione di rendering");
            a("Internal resolution the game is rendered at (the console original is 720p). " +
              "1.5× is exactly Full HD, pixel for pixel on a 1920×1080 monitor; 2× is sharper and smoother but heavier. " +
              "Use 1× on a weak graphics card; 3× and 4× are for powerful ones.",
              "Внутреннее разрешение, в котором рисуется игра (на консоли — 720p). 1.5× — ровно Full HD, пиксель в " +
              "пиксель на мониторе 1920×1080; 2× чётче и глаже, но тяжелее. 1× — для слабой видеокарты, 3× и 4× — для мощных.",
              "Résolution interne du rendu (720p sur la console). 1.5× correspond exactement au Full HD, pixel pour " +
              "pixel sur un écran 1920×1080 ; 2× est plus net et plus lisse mais plus lourd. 1× pour une carte " +
              "graphique modeste ; 3× et 4× pour les cartes puissantes.",
              "Interne Auflösung, in der das Spiel gerendert wird (auf der Konsole 720p). 1.5× ist genau Full HD, " +
              "pixelgenau auf einem 1920×1080-Monitor; 2× ist schärfer und glatter, aber aufwendiger. 1× für schwache " +
              "Grafikkarten, 3× und 4× für starke.",
              "Resolución interna a la que se renderiza el juego (en la consola, 720p). 1.5× es exactamente Full HD, " +
              "píxel a píxel en un monitor de 1920×1080; 2× es más nítido y suave, pero más exigente. 1× para una " +
              "tarjeta gráfica modesta; 3× y 4× para las potentes.",
              "Risoluzione interna a cui il gioco viene renderizzato (sulla console 720p). 1.5× è esattamente Full HD, " +
              "pixel per pixel su un monitor 1920×1080; 2× è più nitido e fluido ma più pesante. 1× per una scheda " +
              "video debole; 3× e 4× per quelle potenti.");
            a("Unlocked frame rate", "Частота выше 30 FPS", "Plus de 30 FPS", "Über 30 FPS", "Más de 30 FPS", "Oltre 30 FPS");
            a("Allow the game to run above 30 FPS.", "Разрешает игре работать выше 30 FPS.", "Autorise le jeu à dépasser 30 FPS.", "Erlaubt dem Spiel mehr als 30 FPS.", "Permite superar los 30 FPS.", "Consente al gioco di superare i 30 FPS.");
            a("Vertical sync", "Вертикальная синхронизация", "Synchronisation verticale", "Vertikale Synchronisation", "Sincronización vertical", "Sincronizzazione verticale");
            a("Synchronize frames to the display to prevent tearing.", "Синхронизирует кадры с дисплеем, чтобы убрать разрывы изображения.", "Synchronise les images avec l’écran pour éviter le déchirement.", "Verhindert Bildrisse durch Synchronisation mit dem Monitor.", "Sincroniza los fotogramas con la pantalla para evitar cortes.", "Sincronizza i fotogrammi con lo schermo per evitare il tearing.");
            a("Could not save game settings", "Не удалось сохранить настройки игры", "Impossible d’enregistrer les paramètres du jeu", "Spieleinstellungen konnten nicht gespeichert werden", "No se pudieron guardar los ajustes del juego", "Impossibile salvare le impostazioni di gioco");
            a("Restore launcher preferences to their defaults. Shared game settings keep their saved values.", "Сбрасывает настройки лаунчера. Общие настройки игры сохраняются.", "Rétablit les préférences du lanceur. Les réglages du jeu restent enregistrés.", "Setzt den Launcher zurück. Spieleinstellungen bleiben erhalten.", "Restaura el lanzador. Los ajustes del juego se conservan.", "Ripristina il launcher. Le impostazioni di gioco vengono conservate.");
            a("FPS limit", "Ограничение FPS", "Limite de FPS", "FPS-Limit", "Límite de FPS", "Limite FPS");
            a("Maximum frame rate; the speed of the game itself does not depend on it. " +
              "60 is the most tested option; above ~150 FPS the processor is usually the limit.",
              "Максимальная частота кадров; скорость самой игры от неё не зависит. 60 — самый проверенный вариант; " +
              "выше ~150 FPS обычно упирается в процессор.",
              "Fréquence d'images maximale ; la vitesse du jeu lui-même n'en dépend pas. 60 est l'option la plus " +
              "testée ; au-delà de ~150 FPS, le processeur est généralement la limite.",
              "Höchste Bildrate; die Geschwindigkeit des Spiels selbst hängt nicht davon ab. 60 ist am besten " +
              "getestet; über ~150 FPS begrenzt meist der Prozessor.",
              "Tasa máxima de fotogramas; la velocidad del juego no depende de ella. 60 es la opción más probada; " +
              "por encima de ~150 FPS el límite suele ser el procesador.",
              "Frequenza massima dei fotogrammi; la velocità del gioco non dipende da essa. 60 è l'opzione più " +
              "collaudata; oltre ~150 FPS di solito il limite è il processore.");
            a("FPS counter", "Счётчик FPS", "Compteur de FPS", "FPS-Anzeige", "Contador de FPS", "Contatore FPS");
            a("DETAILED", "ПОДРОБНО", "DÉTAILLÉ", "DETAILLIERT", "DETALLADO", "DETTAGLIATO");
            a("Frame rate in the corner of the screen. Detailed adds frame time, graphics card load and temperature, " +
              "processor load, video and system memory. F2 switches it in the game.",
              "Частота кадров в углу экрана. «Подробно» добавляет время кадра, загрузку и температуру видеокарты, " +
              "загрузку процессора, видеопамять и оперативную память. В игре переключается клавишей F2.",
              "Fréquence d'images dans le coin de l'écran. Détaillé ajoute le temps d'image, la charge et la " +
              "température de la carte graphique, la charge du processeur, la mémoire vidéo et système. F2 le change en jeu.",
              "Bildrate in der Bildschirmecke. Detailliert zeigt zusätzlich Frametime, Auslastung und Temperatur der " +
              "Grafikkarte, Prozessorauslastung, Video- und Arbeitsspeicher. F2 schaltet im Spiel um.",
              "Tasa de fotogramas en la esquina de la pantalla. Detallado añade el tiempo de fotograma, la carga y " +
              "temperatura de la tarjeta gráfica, la carga del procesador y la memoria de vídeo y del sistema. F2 lo cambia en el juego.",
              "Frequenza dei fotogrammi nell'angolo dello schermo. Dettagliato aggiunge tempo del fotogramma, carico e " +
              "temperatura della scheda video, carico del processore, memoria video e di sistema. F2 lo cambia nel gioco.");
            a("LOW", "НИЗКО", "FAIBLE", "NIEDRIG", "BAJO", "BASSO");
            a("HIGH", "ВЫСОКО", "ÉLEVÉ", "HOCH", "ALTO", "ALTO");

            // --- Controls ---
            a("Mouse aiming", "Прицеливание мышью", "Visée à la souris", "Zielen mit der Maus", "Apuntar con el ratón",
              "Mira con il mouse");
            a("The mouse turns the camera directly, like in PC shooters. When off, the mouse acts as the gamepad's right stick.",
              "Мышь поворачивает камеру напрямую, как в шутерах на ПК. Если выключено, мышь работает как правый стик геймпада.",
              "La souris tourne directement la caméra, comme dans les jeux de tir sur PC. Désactivé, la souris agit " +
              "comme le stick droit de la manette.",
              "Die Maus dreht die Kamera direkt wie in PC-Shootern. Ausgeschaltet wirkt die Maus wie der rechte Stick " +
              "des Controllers.",
              "El ratón gira la cámara directamente, como en los shooters de PC. Desactivado, el ratón actúa como el " +
              "stick derecho del mando.",
              "Il mouse gira la telecamera direttamente, come negli sparatutto per PC. Se disattivato, il mouse fa da " +
              "levetta destra del controller.");
            a("Keyboard button prompts", "Клавиши в подсказках", "Touches du clavier dans les indications",
              "Tastatur-Tasten in Hinweisen", "Teclas en los indicadores", "Tasti nei suggerimenti");
            a("The game shows the keys bound to its buttons instead of the gamepad's (tutorials, hints, menus). " +
              "While a gamepad is in use its buttons come back.",
              "Игра показывает клавиши, назначенные на её кнопки, вместо кнопок геймпада (обучение, подсказки, меню). " +
              "Пока используется геймпад, возвращаются его кнопки.",
              "Le jeu affiche les touches associées à ses boutons au lieu de ceux de la manette (tutoriels, indications, " +
              "menus). Tant qu'une manette est utilisée, ses boutons reviennent.",
              "Das Spiel zeigt die Tasten, die seinen Knöpfen zugewiesen sind, statt der Controller-Knöpfe (Tutorials, " +
              "Hinweise, Menüs). Solange ein Controller benutzt wird, kehren dessen Knöpfe zurück.",
              "El juego muestra las teclas asignadas a sus botones en lugar de los del mando (tutoriales, indicaciones, " +
              "menús). Mientras se usa un mando, vuelven sus botones.",
              "Il gioco mostra i tasti assegnati ai suoi pulsanti invece di quelli del controller (tutorial, suggerimenti, " +
              "menu). Finché si usa un controller, tornano i suoi pulsanti.");
            a("Mouse sensitivity", "Чувствительность мыши", "Sensibilité de la souris", "Mausempfindlichkeit",
              "Sensibilidad del ratón", "Sensibilità del mouse");
            a("How fast the mouse turns the camera. 1.0 is 0.022° per mouse count (as in Source/Quake); the default is 2.0.",
              "Как быстро мышь поворачивает камеру. 1.0 — 0.022° на отсчёт мыши (как в Source/Quake); по умолчанию 2.0.",
              "Vitesse à laquelle la souris tourne la caméra. 1.0 = 0.022° par impulsion (comme dans Source/Quake) ; " +
              "par défaut 2.0.",
              "Wie schnell die Maus die Kamera dreht. 1.0 sind 0.022° pro Mauszählung (wie in Source/Quake); Standard ist 2.0.",
              "Lo rápido que el ratón gira la cámara. 1.0 son 0.022° por cuenta del ratón (como en Source/Quake); " +
              "por defecto, 2.0.",
              "Quanto velocemente il mouse gira la telecamera. 1.0 equivale a 0.022° per conteggio del mouse (come in " +
              "Source/Quake); il predefinito è 2.0.");
            a("Sensitivity when aiming", "Чувствительность при прицеливании", "Sensibilité en visée",
              "Empfindlichkeit beim Zielen", "Sensibilidad al apuntar", "Sensibilità in mira");
            a("Multiplier while aiming (right button, scopes). Turning already accounts for zoom; 1.0 feels the same as unaimed.",
              "Множитель при прицеливании (правая кнопка, оптика). Поворот уже учитывает зум; 1.0 ощущается так же, " +
              "как без прицеливания.",
              "Multiplicateur en visée (bouton droit, lunettes). La rotation tient déjà compte du zoom ; 1.0 donne la " +
              "même sensation que sans viser.",
              "Faktor beim Zielen (rechte Maustaste, Zielfernrohre). Die Drehung berücksichtigt den Zoom bereits; " +
              "1.0 fühlt sich wie ohne Zielen an.",
              "Multiplicador al apuntar (botón derecho, miras). El giro ya tiene en cuenta el zoom; 1.0 se siente " +
              "igual que sin apuntar.",
              "Moltiplicatore durante la mira (tasto destro, mirini). La rotazione tiene già conto dello zoom; 1.0 si " +
              "sente come senza mirare.");
            a("Invert Y axis", "Инверсия оси Y", "Inverser l'axe Y", "Y-Achse umkehren", "Invertir eje Y", "Inverti asse Y");
            a("Mouse up looks down (on top of the inversion setting in the game itself).",
              "Мышь вверх — взгляд вниз (поверх настройки инверсии в самой игре).",
              "Souris vers le haut = regard vers le bas (en plus du réglage d'inversion du jeu).",
              "Maus nach oben blickt nach unten (zusätzlich zur Invertierung im Spiel selbst).",
              "Ratón hacia arriba mira hacia abajo (además del ajuste de inversión del propio juego).",
              "Mouse in alto guarda in basso (in aggiunta all'inversione impostata nel gioco).");
            a("Turret sensitivity", "Чувствительность турели", "Sensibilité de la tourelle",
              "Geschützempfindlichkeit", "Sensibilidad de la torreta", "Sensibilità della torretta");

            // --- Keyboard, Gamepad, Split-screen ---
            a("KEYBOARD", "КЛАВИАТУРА", "CLAVIER", "TASTATUR", "TECLADO", "TASTIERA");
            a("GAMEPAD", "ГЕЙМПАД", "MANETTE", "CONTROLLER", "MANDO", "CONTROLLER");
            a("SPLIT-SCREEN", "РАЗДЕЛЁННЫЙ ЭКРАН", "ÉCRAN PARTAGÉ", "SPLITSCREEN", "PANTALLA DIVIDIDA", "SCHERMO CONDIVISO");
            a("Keys and mouse buttons: the Keyboard tab. Gamepad buttons and sticks: the Gamepad tab. " +
              "Two players on one PC: the Split-Screen tab.",
              "Клавиши и кнопки мыши — вкладка «Клавиатура». Кнопки и стики геймпада — вкладка «Геймпад». " +
              "Двое игроков на одном ПК — вкладка «Разделённый экран».",
              "Touches et boutons de la souris : onglet Clavier. Boutons et sticks de la manette : onglet Manette. " +
              "Deux joueurs sur un PC : onglet Écran partagé.",
              "Tasten und Maustasten: Reiter Tastatur. Controller-Tasten und Sticks: Reiter Controller. " +
              "Zwei Spieler an einem PC: Reiter Splitscreen.",
              "Teclas y botones del ratón: pestaña Teclado. Botones y sticks del mando: pestaña Mando. " +
              "Dos jugadores en un PC: pestaña Pantalla dividida.",
              "Tasti e pulsanti del mouse: scheda Tastiera. Pulsanti e levette del controller: scheda Controller. " +
              "Due giocatori su un PC: scheda Schermo condiviso.");
            a("Enter or click: press the new key or mouse button (hold Shift / Ctrl / Alt for a combination). " +
              "→ or +: add one more key. Delete or ×: clear. Waiting stops after a few seconds.",
              "Enter или щелчок — нажмите новую клавишу или кнопку мыши (с Shift / Ctrl / Alt — сочетание). " +
              "→ или + — добавить ещё одну клавишу. Delete или × — очистить. Ожидание закончится само через несколько секунд.",
              "Entrée ou clic : appuyez sur la nouvelle touche ou le bouton de la souris (avec Maj / Ctrl / Alt : une combinaison). " +
              "→ ou + : ajouter une touche. Suppr ou × : effacer. L'attente s'arrête au bout de quelques secondes.",
              "Enter oder Klick: die neue Taste oder Maustaste drücken (mit Umschalt / Strg / Alt: eine Kombination). " +
              "→ oder +: eine weitere Taste. Entf oder ×: löschen. Das Warten endet nach ein paar Sekunden.",
              "Intro o clic: pulsa la nueva tecla o botón del ratón (con Mayús / Ctrl / Alt: una combinación). " +
              "→ o +: añadir otra tecla. Supr o ×: borrar. La espera termina a los pocos segundos.",
              "Invio o clic: premi il nuovo tasto o pulsante del mouse (con Maiusc / Ctrl / Alt: una combinazione). " +
              "→ o +: aggiungi un altro tasto. Canc o ×: cancella. L'attesa finisce dopo qualche secondo.");
            a("←→: choose the gamepad control that presses this button in the game. Enter or click: press it " +
              "on the gamepad (Xbox controllers). Applies to every gamepad; the game still shows the Xbox buttons.",
              "←→ — выбрать, какая кнопка геймпада нажимает эту кнопку в игре. Enter или щелчок — нажать её " +
              "на геймпаде (контроллеры Xbox). Действует на все геймпады; в игре по-прежнему показываются кнопки Xbox.",
              "←→ : choisir la commande de la manette qui appuie sur ce bouton dans le jeu. Entrée ou clic : l'appuyer " +
              "sur la manette (manettes Xbox). Vaut pour toutes les manettes ; le jeu affiche toujours les boutons Xbox.",
              "←→: wählen, welches Bedienelement des Controllers diese Taste im Spiel drückt. Enter oder Klick: es " +
              "am Controller drücken (Xbox-Controller). Gilt für alle Controller; das Spiel zeigt weiter die Xbox-Tasten.",
              "←→: elige el control del mando que pulsa este botón en el juego. Intro o clic: púlsalo " +
              "en el mando (mandos de Xbox). Vale para todos los mandos; el juego sigue mostrando los botones de Xbox.",
              "←→: scegli il comando del controller che preme questo pulsante nel gioco. Invio o clic: premilo " +
              "sul controller (controller Xbox). Vale per tutti i controller; il gioco mostra ancora i pulsanti Xbox.");
            a("PRESS A KEY… {0}", "НАЖМИТЕ КЛАВИШУ… {0}", "APPUYEZ SUR UNE TOUCHE… {0}", "TASTE DRÜCKEN… {0}",
              "PULSA UNA TECLA… {0}", "PREMI UN TASTO… {0}");
            a("PRESS A BUTTON… {0}", "НАЖМИТЕ КНОПКУ… {0}", "APPUYEZ SUR UN BOUTON… {0}", "TASTE DRÜCKEN… {0}",
              "PULSA UN BOTÓN… {0}", "PREMI UN PULSANTE… {0}");
            a("LMB", "ЛКМ", "CLIC G", "LMT", "CLIC IZQ", "TASTO SIN");
            a("RMB", "ПКМ", "CLIC D", "RMT", "CLIC DER", "TASTO DES");
            a("MMB", "СКМ", "CLIC M", "MMT", "CLIC CEN", "TASTO CEN");
            a("MOUSE 4", "МЫШЬ 4", "SOURIS 4", "MAUS 4", "RATÓN 4", "MOUSE 4");
            a("MOUSE 5", "МЫШЬ 5", "SOURIS 5", "MAUS 5", "RATÓN 5", "MOUSE 5");
            a("Move forward", "Вперёд", "Avancer", "Vorwärts", "Avanzar", "Avanti");
            a("Move back", "Назад", "Reculer", "Rückwärts", "Retroceder", "Indietro");
            a("Move left", "Влево", "Aller à gauche", "Nach links", "Izquierda", "Sinistra");
            a("Move right", "Вправо", "Aller à droite", "Nach rechts", "Derecha", "Destra");
            a("Crouch (L3)", "Присесть (L3)", "S'accroupir (L3)", "Ducken (L3)", "Agacharse (L3)", "Accovacciati (L3)");
            a("Fire (RT)", "Огонь (RT)", "Tirer (RT)", "Feuern (RT)", "Disparar (RT)", "Fuoco (RT)");
            a("Aim (LT)", "Прицел (LT)", "Viser (LT)", "Zielen (LT)", "Apuntar (LT)", "Mira (LT)");
            a("Switch camera shoulder (R3)", "Смена плеча камеры (R3)", "Changer d'épaule de la caméra (R3)",
              "Kameraschulter wechseln (R3)", "Cambiar el hombro de la cámara (R3)", "Cambia spalla della telecamera (R3)");
            a("R3: camera shoulder", "R3: плечо камеры", "R3 : épaule de la caméra", "R3: Kameraschulter",
              "R3: hombro de la cámara", "R3: spalla della telecamera");
            a("Action (A)", "Действие (A)", "Action (A)", "Aktion (A)", "Acción (A)", "Azione (A)");
            a("Feign death", "Притвориться мёртвым", "Feindre la mort", "Sich tot stellen", "Fingir la muerte", "Fingersi morti");
            a("Roll / take cover (A)", "Перекат / укрытие (A)", "Roulade / se mettre à couvert (A)", "Rolle / in Deckung (A)",
              "Rodar / cubrirse (A)", "Capriola / copertura (A)");
            a("Hold to sprint", "Бег (удерживать)", "Maintenir pour sprinter", "Zum Sprinten halten",
              "Mantener para correr", "Tieni premuto per scattare");
            a("Primary weapon (with Y: D-pad up)", "Основное оружие (с Y: крестовина вверх)",
              "Arme principale (avec Y : croix haut)", "Primärwaffe (mit Y: Steuerkreuz oben)",
              "Arma principal (con Y: cruceta arriba)", "Arma primaria (con Y: croce su)");
            a("Secondary weapon (with Y: D-pad left)", "Второе оружие (с Y: крестовина влево)",
              "Arme secondaire (avec Y : croix gauche)", "Sekundärwaffe (mit Y: Steuerkreuz links)",
              "Arma secundaria (con Y: cruceta izquierda)", "Arma secondaria (con Y: croce sinistra)");
            a("Special weapon (with Y: D-pad right)", "Спецоружие (с Y: крестовина вправо)",
              "Arme spéciale (avec Y : croix droite)", "Spezialwaffe (mit Y: Steuerkreuz rechts)",
              "Arma especial (con Y: cruceta derecha)", "Arma speciale (con Y: croce destra)");
            a("D-pad down / partner camera", "Крестовина вниз / камера напарника", "Croix bas / caméra du partenaire",
              "Steuerkreuz unten / Partnerkamera", "Cruceta abajo / cámara del compañero", "Croce giù / telecamera del partner");
            a("Everything A does / confirm (A)", "Всё, что делает A / выбор (A)", "Tout ce que fait A / valider (A)",
              "Alles, was A tut / bestätigen (A)", "Todo lo que hace A / confirmar (A)", "Tutto ciò che fa A / conferma (A)");
            a("Right stick press (R3)", "Нажатие правого стика (R3)", "Clic du stick droit (R3)", "Rechter Stick drücken (R3)",
              "Pulsar stick derecho (R3)", "Pressione levetta destra (R3)");
            a("Look up (right stick)", "Взгляд вверх (правый стик)", "Regarder en haut (stick droit)", "Nach oben sehen (rechter Stick)",
              "Mirar arriba (stick derecho)", "Guarda su (levetta destra)");
            a("Look down (right stick)", "Взгляд вниз (правый стик)", "Regarder en bas (stick droit)", "Nach unten sehen (rechter Stick)",
              "Mirar abajo (stick derecho)", "Guarda giù (levetta destra)");
            a("Look left (right stick)", "Взгляд влево (правый стик)", "Regarder à gauche (stick droit)", "Nach links sehen (rechter Stick)",
              "Mirar a la izquierda (stick derecho)", "Guarda a sinistra (levetta destra)");
            a("Look right (right stick)", "Взгляд вправо (правый стик)", "Regarder à droite (stick droit)", "Nach rechts sehen (rechter Stick)",
              "Mirar a la derecha (stick derecho)", "Guarda a destra (levetta destra)");
            a("GPS (Back)", "GPS (Back)", "GPS (Back)", "GPS (Back)", "GPS (Back)", "GPS (Back)");
            a("Pause (Start)", "Пауза (Start)", "Pause (Start)", "Pause (Start)", "Pausa (Start)", "Pausa (Start)");
            a("Guide button", "Кнопка Guide", "Bouton Guide", "Guide-Taste", "Botón Guía", "Pulsante Guida");
            a("Key bindings", "Назначение клавиш", "Touches", "Tastenbelegung", "Teclas", "Tasti");
            a("Return every key to the default layout (WASD, mouse).", "Вернуть все клавиши по умолчанию (WASD, мышь).",
              "Remettre toutes les touches par défaut (WASD, souris).", "Alle Tasten auf die Standardbelegung (WASD, Maus) zurücksetzen.",
              "Devolver todas las teclas a la distribución por defecto (WASD, ratón).",
              "Riporta tutti i tasti alla disposizione predefinita (WASD, mouse).");
            a("Default keys restored", "Клавиши по умолчанию восстановлены", "Touches par défaut rétablies",
              "Standardtasten wiederhergestellt", "Teclas por defecto restablecidas", "Tasti predefiniti ripristinati");
            a("X: reload", "X: перезарядка", "X : recharger", "X: nachladen", "X: recargar", "X: ricarica");
            a("RT: fire", "RT: огонь", "RT : tirer", "RT: feuern", "RT: disparar", "RT: fuoco");
            a("LT: aim", "LT: прицел", "LT : viser", "LT: zielen", "LT: apuntar", "LT: mira");
            a("L3: crouch", "L3: присесть", "L3 : s'accroupir", "L3: ducken", "L3: agacharse", "L3: accovacciati");
            a("D-pad up", "Крестовина вверх", "Croix haut", "Steuerkreuz oben", "Cruceta arriba", "Croce su");
            a("D-pad down", "Крестовина вниз", "Croix bas", "Steuerkreuz unten", "Cruceta abajo", "Croce giù");
            a("D-pad left", "Крестовина влево", "Croix gauche", "Steuerkreuz links", "Cruceta izquierda", "Croce sinistra");
            a("D-pad right", "Крестовина вправо", "Croix droite", "Steuerkreuz rechts", "Cruceta derecha", "Croce destra");
            a("Back: GPS", "Back: GPS", "Back : GPS", "Back: GPS", "Back: GPS", "Back: GPS");
            a("Start: pause", "Start: пауза", "Start : pause", "Start: Pause", "Start: pausa", "Start: pausa");
            a("LEFT STICK", "ЛЕВЫЙ СТИК", "STICK GAUCHE", "LINKER STICK", "STICK IZQUIERDO", "LEVETTA SINISTRA");
            a("RIGHT STICK", "ПРАВЫЙ СТИК", "STICK DROIT", "RECHTER STICK", "STICK DERECHO", "LEVETTA DESTRA");
            a("Movement (left stick)", "Движение (левый стик)", "Déplacement (stick gauche)", "Bewegung (linker Stick)",
              "Movimiento (stick izquierdo)", "Movimento (levetta sinistra)");
            a("Camera (right stick)", "Камера (правый стик)", "Caméra (stick droit)", "Kamera (rechter Stick)",
              "Cámara (stick derecho)", "Telecamera (levetta destra)");
            a("Which stick of the gamepad moves the character. Swap both to play with the sticks swapped.",
              "Какой стик геймпада двигает персонажа. Поменяйте оба, чтобы играть с переставленными стиками.",
              "Quel stick de la manette déplace le personnage. Échangez les deux pour jouer avec les sticks inversés.",
              "Welcher Stick des Controllers die Figur bewegt. Beide tauschen, um mit vertauschten Sticks zu spielen.",
              "Qué stick del mando mueve al personaje. Cambia los dos para jugar con los sticks intercambiados.",
              "Quale levetta del controller muove il personaggio. Scambia entrambe per giocare con le levette invertite.");
            a("Which stick of the gamepad turns the camera and aims.", "Какой стик геймпада поворачивает камеру и целится.",
              "Quel stick de la manette tourne la caméra et vise.", "Welcher Stick des Controllers die Kamera dreht und zielt.",
              "Qué stick del mando gira la cámara y apunta.", "Quale levetta del controller gira la telecamera e mira.");
            a("Invert movement stick Y", "Инверсия Y стика движения", "Inverser l'axe Y du déplacement", "Bewegungsstick Y umkehren",
              "Invertir eje Y del movimiento", "Inverti asse Y del movimento");
            a("Invert camera stick Y", "Инверсия Y стика камеры", "Inverser l'axe Y de la caméra", "Kamerastick Y umkehren",
              "Invertir eje Y de la cámara", "Inverti asse Y della telecamera");
            a("Up on the movement stick walks backwards.", "Стик движения вверх — идти назад.",
              "Pousser le stick de déplacement vers le haut fait reculer.", "Bewegungsstick nach oben geht rückwärts.",
              "Arriba en el stick de movimiento camina hacia atrás.", "Su sulla levetta di movimento cammina all'indietro.");
            a("Up on the camera stick looks down (on top of the Invert Y option in the game itself).",
              "Стик камеры вверх — взгляд вниз (поверх настройки инверсии Y в самой игре).",
              "Pousser le stick de caméra vers le haut fait regarder en bas (en plus de l'option Inverser Y du jeu).",
              "Kamerastick nach oben sieht nach unten (zusätzlich zur Option Y umkehren im Spiel).",
              "Arriba en el stick de cámara mira abajo (además de la opción Invertir Y del propio juego).",
              "Su sulla levetta della telecamera guarda in basso (oltre all'opzione Inverti Y del gioco).");
            a("Gamepad layout", "Раскладка геймпада", "Disposition de la manette", "Controller-Belegung", "Distribución del mando",
              "Disposizione del controller");
            a("Return every gamepad button to the console layout.", "Вернуть все кнопки геймпада как на консоли.",
              "Remettre tous les boutons de la manette comme sur la console.", "Alle Controller-Tasten auf die Konsolenbelegung zurücksetzen.",
              "Devolver todos los botones del mando a la distribución de la consola.",
              "Riporta tutti i pulsanti del controller alla disposizione della console.");
            a("Default gamepad layout restored", "Раскладка геймпада по умолчанию восстановлена", "Disposition de la manette rétablie",
              "Standard-Controllerbelegung wiederhergestellt", "Distribución del mando restablecida",
              "Disposizione del controller ripristinata");
            a("Split-screen", "Разделённый экран", "Écran partagé", "Splitscreen", "Pantalla dividida", "Schermo condiviso");
            a("Two players on one PC, each with their own half of the screen. On Play the game starts at once, without " +
              "looking for a network host. Off: every device controls player 1.",
              "Двое игроков на одном ПК, у каждого своя половина экрана. По «Играть» игра запускается сразу, без " +
              "поиска хоста в сети. Выкл.: все устройства управляют игроком 1.",
              "Deux joueurs sur un PC, chacun avec sa moitié de l'écran. Jouer lance le jeu tout de suite, sans " +
              "chercher d'hôte sur le réseau. Désactivé : tous les périphériques contrôlent le joueur 1.",
              "Zwei Spieler an einem PC, jeder mit seiner Bildschirmhälfte. Spielen startet das Spiel sofort, ohne " +
              "einen Host im Netzwerk zu suchen. Aus: alle Geräte steuern Spieler 1.",
              "Dos jugadores en un PC, cada uno con su mitad de la pantalla. Jugar inicia el juego enseguida, sin " +
              "buscar un anfitrión en la red. Desactivado: todos los dispositivos controlan al jugador 1.",
              "Due giocatori su un PC, ognuno con la sua metà dello schermo. Gioca avvia subito il gioco, senza " +
              "cercare un host in rete. Disattivato: tutti i dispositivi controllano il giocatore 1.");
            a("Player 1 name", "Имя игрока 1", "Nom du joueur 1", "Name von Spieler 1", "Nombre del jugador 1", "Nome giocatore 1");
            a("Player 2 name", "Имя игрока 2", "Nom du joueur 2", "Name von Spieler 2", "Nombre del jugador 2", "Nome giocatore 2");
            a("Gamertag of player 1 (up to 15 characters), the same as Network → Player name. Empty: the computer's name.",
              "Геймертег игрока 1 (до 15 символов), то же, что «Сеть → Имя игрока». Пусто — имя компьютера.",
              "Gamertag du joueur 1 (15 caractères max.), le même que Réseau → Nom du joueur. Vide : le nom de l'ordinateur.",
              "Gamertag von Spieler 1 (bis 15 Zeichen), wie Netzwerk → Spielername. Leer: der Name des Computers.",
              "Gamertag del jugador 1 (hasta 15 caracteres), el mismo que Red → Nombre del jugador. Vacío: el nombre del PC.",
              "Gamertag del giocatore 1 (fino a 15 caratteri), lo stesso di Rete → Nome giocatore. Vuoto: il nome del computer.");
            a("Gamertag of player 2 (up to 15 characters); their own profile and settings. " +
              "Empty: player 1's name with (1) after it.",
              "Геймертег игрока 2 (до 15 символов); у него свой профиль и настройки. " +
              "Пусто — имя игрока 1 с (1) в конце.",
              "Gamertag du joueur 2 (15 caractères max.) ; son propre profil et ses réglages. " +
              "Vide : le nom du joueur 1 suivi de (1).",
              "Gamertag von Spieler 2 (bis 15 Zeichen); eigenes Profil und eigene Einstellungen. " +
              "Leer: der Name von Spieler 1 mit (1) dahinter.",
              "Gamertag del jugador 2 (hasta 15 caracteres); su propio perfil y ajustes. " +
              "Vacío: el nombre del jugador 1 con (1) detrás.",
              "Gamertag del giocatore 2 (fino a 15 caratteri); il suo profilo e le sue impostazioni. " +
              "Vuoto: il nome del giocatore 1 seguito da (1).");
            a("Player 1 controls", "Управление игрока 1", "Commandes du joueur 1", "Steuerung von Spieler 1",
              "Controles del jugador 1", "Comandi del giocatore 1");
            a("Player 2 controls", "Управление игрока 2", "Commandes du joueur 2", "Steuerung von Spieler 2",
              "Controles del jugador 2", "Comandi del giocatore 2");
            a("The devices of player 1. Gamepads are numbered in the order the game finds them (usually the order " +
              "they were connected): if the players' pads turn out swapped, swap them here. " +
              "Any gamepad: every gamepad the other player does not have.",
              "Устройства игрока 1. Геймпады нумеруются в том порядке, в каком их находит игра (обычно в порядке " +
              "подключения): если геймпады игроков перепутались, поменяйте их здесь. " +
              "Любой геймпад — все геймпады, которых нет у другого игрока.",
              "Les périphériques du joueur 1. Les manettes sont numérotées dans l'ordre où le jeu les trouve (en général l'ordre " +
              "de branchement) : si les manettes des joueurs sont inversées, échangez-les ici. " +
              "N'importe quelle manette : toutes celles que l'autre joueur n'a pas.",
              "Die Geräte von Spieler 1. Controller werden in der Reihenfolge nummeriert, in der das Spiel sie findet (meist die " +
              "Reihenfolge des Anschließens): Sind die Controller vertauscht, hier tauschen. " +
              "Beliebiger Controller: jeder, den der andere Spieler nicht hat.",
              "Los dispositivos del jugador 1. Los mandos se numeran en el orden en que el juego los encuentra (normalmente el " +
              "orden de conexión): si los mandos de los jugadores salen cambiados, cámbialos aquí. " +
              "Cualquier mando: todos los que no tiene el otro jugador.",
              "I dispositivi del giocatore 1. I controller sono numerati nell'ordine in cui il gioco li trova (di solito l'ordine " +
              "di collegamento): se i controller dei giocatori risultano scambiati, scambiali qui. " +
              "Qualsiasi controller: tutti quelli che l'altro giocatore non ha.");
            a("The devices of player 2. The mouse aims for whoever has the keyboard. " +
              "Any gamepad: every gamepad the other player does not have.",
              "Устройства игрока 2. Мышь целится за того, у кого клавиатура. " +
              "Любой геймпад — все геймпады, которых нет у другого игрока.",
              "Les périphériques du joueur 2. La souris vise pour celui qui a le clavier. " +
              "N'importe quelle manette : toutes celles que l'autre joueur n'a pas.",
              "Die Geräte von Spieler 2. Die Maus zielt für den, der die Tastatur hat. " +
              "Beliebiger Controller: jeder, den der andere Spieler nicht hat.",
              "Los dispositivos del jugador 2. El ratón apunta para quien tiene el teclado. " +
              "Cualquier mando: todos los que no tiene el otro jugador.",
              "I dispositivi del giocatore 2. Il mouse mira per chi ha la tastiera. " +
              "Qualsiasi controller: tutti quelli che l'altro giocatore non ha.");
            a("KEYBOARD + MOUSE", "КЛАВ. + МЫШЬ", "CLAVIER + SOURIS", "TASTATUR + MAUS", "TECLADO + RATÓN", "TASTIERA + MOUSE");
            a("ANY GAMEPAD", "ЛЮБОЙ ГЕЙМПАД", "TOUTE MANETTE", "JEDER CONTROLLER", "CUALQUIER MANDO", "QUALSIASI CONTROLLER");
            a("GAMEPAD 1", "ГЕЙМПАД 1", "MANETTE 1", "CONTROLLER 1", "MANDO 1", "CONTROLLER 1");
            a("GAMEPAD 2", "ГЕЙМПАД 2", "MANETTE 2", "CONTROLLER 2", "MANDO 2", "CONTROLLER 2");
            a("GAMEPAD 3", "ГЕЙМПАД 3", "MANETTE 3", "CONTROLLER 3", "MANDO 3", "CONTROLLER 3");
            a("GAMEPAD 4", "ГЕЙМПАД 4", "MANETTE 4", "CONTROLLER 4", "MANDO 4", "CONTROLLER 4");
            a("KEYBOARD + ANY PAD", "КЛАВ. + ЛЮБОЙ", "CLAVIER + MANETTE", "TASTATUR + CONTR.", "TECLADO + MANDO", "TASTIERA + CONTR.");
            a("KEYBOARD + PAD 1", "КЛАВ. + ГЕЙМПАД 1", "CLAVIER + MANETTE 1", "TASTATUR + CONTR. 1", "TECLADO + MANDO 1",
              "TASTIERA + CONTR. 1");
            a("KEYBOARD + PAD 2", "КЛАВ. + ГЕЙМПАД 2", "CLAVIER + MANETTE 2", "TASTATUR + CONTR. 2", "TECLADO + MANDO 2",
              "TASTIERA + CONTR. 2");
            a("GAMEPAD {0}", "ГЕЙМПАД {0}", "MANETTE {0}", "CONTROLLER {0}", "MANDO {0}", "CONTROLLER {0}");
            a("KEYBOARD + PAD {0}", "КЛАВ. + ГЕЙМПАД {0}", "CLAVIER + MANETTE {0}", "TASTATUR + CONTR. {0}", "TECLADO + MANDO {0}",
              "TASTIERA + CONTR. {0}");
            a("not connected", "не подключён", "non branchée", "nicht angeschlossen", "no conectado", "non collegato");
            a("Game controller", "Игровой контроллер", "Manette de jeu", "Gamecontroller", "Mando de juego", "Controller di gioco");
            a("No gamepads connected.", "Геймпады не подключены.", "Aucune manette branchée.", "Keine Controller angeschlossen.",
              "No hay mandos conectados.", "Nessun controller collegato.");
            a("Connected:", "Подключены:", "Branchées :", "Angeschlossen:", "Conectados:", "Collegati:");
            a("gamepad {0} - {1}", "геймпад {0} — {1}", "manette {0} - {1}", "Controller {0} - {1}", "mando {0} - {1}",
              "controller {0} - {1}");
            a("Both players have the keyboard: it goes to player 1.", "Клавиатура у обоих игроков — она достанется игроку 1.",
              "Les deux joueurs ont le clavier : il revient au joueur 1.", "Beide Spieler haben die Tastatur: sie geht an Spieler 1.",
              "Los dos jugadores tienen el teclado: será del jugador 1.", "Entrambi i giocatori hanno la tastiera: va al giocatore 1.");
            a("Both players have gamepad {0}: it goes to player 1.", "Геймпад {0} у обоих игроков — он достанется игроку 1.",
              "Les deux joueurs ont la manette {0} : elle revient au joueur 1.", "Beide Spieler haben Controller {0}: er geht an Spieler 1.",
              "Los dos jugadores tienen el mando {0}: será del jugador 1.", "Entrambi i giocatori hanno il controller {0}: va al giocatore 1.");
            a("Any gamepad for both players: they all go to player 1.", "«Любой геймпад» у обоих — все геймпады достанутся игроку 1.",
              "Toute manette pour les deux joueurs : elles reviennent toutes au joueur 1.",
              "Jeder Controller für beide Spieler: alle gehen an Spieler 1.",
              "Cualquier mando para los dos jugadores: todos serán del jugador 1.",
              "Qualsiasi controller per entrambi: vanno tutti al giocatore 1.");
            a("Gamepad {0} is not connected.", "Геймпад {0} не подключён.", "La manette {0} n'est pas branchée.",
              "Controller {0} ist nicht angeschlossen.", "El mando {0} no está conectado.", "Il controller {0} non è collegato.");
            a("In the game: Campaign Mode → Splitscreen; player 2 signs in with their device when asked.",
              "В игре: «Кампания» → «Разделенный экран»; игрок 2 входит со своего устройства, когда игра попросит.",
              "Dans le jeu : Mode Campagne → Écran partagé ; le joueur 2 se connecte avec son périphérique quand le jeu le demande.",
              "Im Spiel: Kampagnenmodus → Splitscreen; Spieler 2 meldet sich mit seinem Gerät an, wenn das Spiel fragt.",
              "En el juego: Modo Campaña → Pantalla dividida; el jugador 2 inicia sesión con su dispositivo cuando se le pida.",
              "Nel gioco: Modalità Campagna → Schermo condiviso; il giocatore 2 accede con il suo dispositivo quando richiesto.");
            a("Starting split-screen", "Запуск на разделённом экране", "Lancement en écran partagé", "Splitscreen wird gestartet",
              "Iniciando pantalla dividida", "Avvio a schermo condiviso");

            // --- Network ---
            a("Player name", "Имя игрока", "Nom du joueur", "Spielername", "Nombre del jugador", "Nome giocatore");
            a("CHECKING THE NAME…", "ПРОВЕРКА НИКА…", "VÉRIFICATION DU NOM…", "NAME WIRD GEPRÜFT…", "COMPROBANDO EL NOMBRE…", "VERIFICA DEL NOME…");
            a("Your name: Latin letters, digits, _ and - (up to 15). On the OpenPortroid server it is yours alone: " +
              "the first to take it keeps it (it is freed after 180 days unused), and friends find you by it. Empty: the computer's name.",
              "Твой ник: латиница, цифры, _ и - (до 15). На сервере OpenPortroid он только твой: " +
              "кто первый занял, тот и владеет (освобождается через 180 дней без игры), по нему тебя находят друзья. Пусто — имя компьютера.",
              "Ton nom : lettres latines, chiffres, _ et - (15 max.). Sur le serveur OpenPortroid il n'est qu'à toi : " +
              "le premier qui le prend le garde (libéré après 180 jours sans jeu), et tes amis te trouvent par lui. Vide : le nom de l'ordinateur.",
              "Dein Name: lateinische Buchstaben, Ziffern, _ und - (bis 15). Auf dem OpenPortroid-Server gehört er nur dir: " +
              "wer ihn zuerst nimmt, behält ihn (nach 180 Tagen ohne Spiel wieder frei), Freunde finden dich darüber. Leer: der Name des Computers.",
              "Tu nombre: letras latinas, dígitos, _ y - (hasta 15). En el servidor OpenPortroid es solo tuyo: " +
              "quien lo toma primero lo conserva (se libera tras 180 días sin jugar) y tus amigos te encuentran por él. Vacío: el nombre del equipo.",
              "Il tuo nome: lettere latine, cifre, _ e - (fino a 15). Sul server OpenPortroid è solo tuo: " +
              "chi lo prende per primo lo tiene (si libera dopo 180 giorni senza gioco) e gli amici ti trovano con esso. Vuoto: il nome del computer.");
            a("The name {0} is yours.", "Ник {0} твой.", "Le nom {0} est à toi.", "Der Name {0} gehört dir.", "El nombre {0} es tuyo.", "Il nome {0} è tuo.");
            a("The name {0} is free: it becomes yours when you press Play.",
              "Ник {0} свободен: станет твоим, когда нажмёшь «Играть».",
              "Le nom {0} est libre : il sera à toi quand tu appuieras sur Jouer.",
              "Der Name {0} ist frei: er gehört dir, sobald du Spielen drückst.",
              "El nombre {0} está libre: será tuyo al pulsar Jugar.",
              "Il nome {0} è libero: diventa tuo quando premi Gioca.");
            a("The name {0} is taken by another player: choose another.",
              "Ник {0} занят другим игроком: выбери другой.",
              "Le nom {0} est pris par un autre joueur : choisis-en un autre.",
              "Der Name {0} ist von einem anderen Spieler belegt: wähle einen anderen.",
              "El nombre {0} lo usa otro jugador: elige otro.",
              "Il nome {0} è di un altro giocatore: scegline un altro.");
            a("Only Latin letters, digits, _ and - (up to 15).",
              "Только латиница, цифры, _ и - (до 15).",
              "Seulement lettres latines, chiffres, _ et - (15 max.).",
              "Nur lateinische Buchstaben, Ziffern, _ und - (bis 15).",
              "Solo letras latinas, dígitos, _ y - (hasta 15).",
              "Solo lettere latine, cifre, _ e - (fino a 15).");
            a("Checking the name {0}…", "Проверка ника {0}…", "Vérification du nom {0}…", "Name {0} wird geprüft…",
              "Comprobando el nombre {0}…", "Verifica del nome {0}…");
            a("The OpenPortroid server does not answer: the name could not be checked.",
              "Сервер OpenPortroid не отвечает: ник не проверить.",
              "Le serveur OpenPortroid ne répond pas : le nom n'a pas pu être vérifié.",
              "Der OpenPortroid-Server antwortet nicht: der Name konnte nicht geprüft werden.",
              "El servidor OpenPortroid no responde: no se pudo comprobar el nombre.",
              "Il server OpenPortroid non risponde: impossibile verificare il nome.");
            a("The name {0} is taken: choose another in Settings → Network",
              "Ник {0} занят: выбери другой в Настройки → Сеть",
              "Le nom {0} est pris : choisis-en un autre dans Paramètres → Réseau",
              "Der Name {0} ist belegt: wähle einen anderen unter Einstellungen → Netzwerk",
              "El nombre {0} está ocupado: elige otro en Ajustes → Red",
              "Il nome {0} è occupato: scegline un altro in Impostazioni → Rete");
            a("Player key", "Ключ игрока", "Clé du joueur", "Spielerschlüssel", "Clave del jugador", "Chiave del giocatore");
            a("Load a key", "Загрузить ключ", "Charger une clé", "Schlüssel laden", "Cargar una clave", "Carica una chiave");
            a("COPY", "КОПИРОВАТЬ", "COPIER", "KOPIEREN", "COPIAR", "COPIA");
            a("PASTE", "ВСТАВИТЬ", "COLLER", "EINFÜGEN", "PEGAR", "INCOLLA");

            // --- Network: the connection check (NatCheck) ---
            a("Steam is running. You are signed in.", "Steam запущен. Вход в аккаунт выполнен.",
              "Steam est lancé. Tu es connecté à ton compte.", "Steam läuft. Du bist angemeldet.",
              "Steam está abierto. Has iniciado sesión.", "Steam è in esecuzione. Accesso effettuato.");
            a("Steam is not running. Start Steam and sign in.", "Steam не запущен. Откройте Steam и войдите в аккаунт.",
              "Steam est fermé. Lance Steam et connecte-toi.", "Steam läuft nicht. Starte Steam und melde dich an.",
              "Steam está cerrado. Abre Steam e inicia sesión.", "Steam non è in esecuzione. Avvia Steam e accedi.");
            a("Steam is running. Sign in to your account.", "Steam запущен. Войдите в аккаунт.",
              "Steam est lancé. Connecte-toi à ton compte.", "Steam läuft. Melde dich an.",
              "Steam está abierto. Inicia sesión.", "Steam è in esecuzione. Accedi al tuo account.");
            a("Could not check Steam. Open the Steam client and try again.", "Не удалось проверить Steam. Откройте клиент Steam и повторите проверку.",
              "Vérification impossible. Ouvre Steam et réessaie.", "Prüfung fehlgeschlagen. Öffne Steam und versuche es erneut.",
              "No se pudo comprobar Steam. Abre Steam y vuelve a intentarlo.", "Verifica non riuscita. Apri Steam e riprova.");
            a("Checks whether Steam is running and you are signed in. This does not test access to online lobbies.",
              "Проверяет, запущен ли Steam и выполнен ли вход в аккаунт. Доступ к сетевым лобби не проверяется.",
              "Vérifie si Steam est lancé et si tu es connecté à ton compte. L’accès aux salons en ligne n’est pas testé.",
              "Prüft, ob Steam läuft und du angemeldet bist. Der Zugriff auf Online-Lobbys wird nicht geprüft.",
              "Comprueba si Steam está abierto y has iniciado sesión. No comprueba el acceso a las salas en línea.",
              "Verifica se Steam è in esecuzione e se hai effettuato l’accesso. Non verifica l’accesso alle lobby online.");
            a("Connection check", "Проверка связи", "Test de connexion", "Verbindungstest", "Prueba de conexión", "Test di connessione");
            a("CHECK", "ПРОВЕРИТЬ", "TESTER", "PRÜFEN", "PROBAR", "VERIFICA");
            a("Finds out whether your router lets the game go straight to the partner (NAT) and measures the ping to " +
              "the OpenPortroid server, which carries the game when it cannot go straight. Asks two public STUN " +
              "servers (Cloudflare, Google) for your address as they see it.",
              "Выясняет, пустит ли роутер игру напрямую к напарнику (NAT), и меряет пинг до сервера OpenPortroid, " +
              "через который игра идёт, когда напрямую не выходит. Спрашивает у двух публичных STUN-серверов " +
              "(Cloudflare, Google), каким они видят твой адрес.",
              "Vérifie si ton routeur laisse le jeu aller directement chez le partenaire (NAT) et mesure le ping vers " +
              "le serveur OpenPortroid, qui transporte le jeu quand ce n'est pas possible. Demande à deux serveurs STUN " +
              "publics (Cloudflare, Google) ton adresse telle qu'ils la voient.",
              "Prüft, ob dein Router das Spiel direkt zum Partner lässt (NAT), und misst den Ping zum OpenPortroid-Server, " +
              "der das Spiel überträgt, wenn es nicht direkt geht. Fragt zwei öffentliche STUN-Server (Cloudflare, Google), " +
              "wie sie deine Adresse sehen.",
              "Comprueba si tu router deja que el juego vaya directo al compañero (NAT) y mide el ping al servidor " +
              "OpenPortroid, que lleva el juego cuando no puede ir directo. Pregunta a dos servidores STUN públicos " +
              "(Cloudflare, Google) cómo ven tu dirección.",
              "Verifica se il router lascia andare il gioco direttamente dal compagno (NAT) e misura il ping verso il " +
              "server OpenPortroid, che porta il gioco quando non può andare diretto. Chiede a due server STUN pubblici " +
              "(Cloudflare, Google) come vedono il tuo indirizzo.");
            a("Checking the connection to the OpenPortroid server…", "Проверяю связь с сервером OpenPortroid…",
              "Test de la connexion au serveur OpenPortroid…", "Verbindung zum OpenPortroid-Server wird geprüft…",
              "Comprobando la conexión con el servidor OpenPortroid…", "Verifica della connessione al server OpenPortroid…");
            a("Checking again…", "Проверяю ещё раз…", "Nouveau test…", "Erneute Prüfung…", "Comprobando de nuevo…", "Nuova verifica…");
            a("the server's relay does not answer", "ретранслятор сервера не отвечает", "le relais du serveur ne répond pas",
              "das Relay des Servers antwortet nicht", "el relé del servidor no responde", "il relay del server non risponde");
            a("ping to the server {0} ms", "пинг до сервера {0} мс", "ping vers le serveur {0} ms", "Ping zum Server {0} ms",
              "ping al servidor {0} ms", "ping verso il server {0} ms");
            a("No NAT: your PC is reachable from the internet.", "NAT нет: твой ПК доступен из интернета.",
              "Pas de NAT : ton PC est joignable depuis Internet.", "Kein NAT: dein PC ist aus dem Internet erreichbar.",
              "Sin NAT: tu PC es accesible desde Internet.", "Nessun NAT: il tuo PC è raggiungibile da Internet.");
            a("NAT: normal. The game will go straight between the PCs with most partners.",
              "NAT обычный: с большинством напарников игра пойдёт напрямую между ПК.",
              "NAT normal : avec la plupart des partenaires, le jeu ira directement entre les PC.",
              "NAT normal: mit den meisten Partnern läuft das Spiel direkt zwischen den PCs.",
              "NAT normal: con la mayoría de compañeros el juego irá directo entre los PC.",
              "NAT normale: con la maggior parte dei compagni il gioco andrà diretto tra i PC.");
            a("NAT: symmetric. With most partners the game will go through the server.",
              "NAT симметричный: с большинством напарников игра пойдёт через сервер.",
              "NAT symétrique : avec la plupart des partenaires, le jeu passera par le serveur.",
              "NAT symmetrisch: mit den meisten Partnern läuft das Spiel über den Server.",
              "NAT simétrico: con la mayoría de compañeros el juego irá a través del servidor.",
              "NAT simmetrico: con la maggior parte dei compagni il gioco passerà dal server.");
            a("NAT: unknown (the STUN servers did not answer).", "NAT не определён (STUN-серверы не ответили).",
              "NAT inconnu (les serveurs STUN n'ont pas répondu).", "NAT unbekannt (die STUN-Server antworteten nicht).",
              "NAT desconocido (los servidores STUN no respondieron).", "NAT sconosciuto (i server STUN non hanno risposto).");
            a("UDP to the server is blocked: OpenPortroid will not work here. Use LAN with Radmin VPN or ZeroTier.",
              "UDP до сервера закрыт: OpenPortroid здесь работать не будет. Играй в режиме LAN через Radmin VPN или ZeroTier.",
              "L'UDP vers le serveur est bloqué : OpenPortroid ne marchera pas ici. Utilise LAN avec Radmin VPN ou ZeroTier.",
              "UDP zum Server ist blockiert: OpenPortroid funktioniert hier nicht. Nutze LAN mit Radmin VPN oder ZeroTier.",
              "El UDP al servidor está bloqueado: OpenPortroid no funcionará aquí. Usa LAN con Radmin VPN o ZeroTier.",
              "L'UDP verso il server è bloccato: OpenPortroid qui non funzionerà. Usa LAN con Radmin VPN o ZeroTier.");
            a("OpenPortroid suits you; the server's ping matters only if the partner's router is strict.",
              "OpenPortroid тебе подходит; пинг до сервера важен, только если у напарника строгий роутер.",
              "OpenPortroid te convient ; le ping du serveur ne compte que si le routeur du partenaire est strict.",
              "OpenPortroid passt; der Ping zum Server zählt nur, wenn der Router des Partners streng ist.",
              "OpenPortroid te sirve; el ping al servidor solo importa si el router del compañero es estricto.",
              "OpenPortroid fa per te; il ping del server conta solo se il router del compagno è restrittivo.");
            a("Through the server the delay is about your ping plus the partner's: this will lag. " +
              "Better: LAN with Radmin VPN or ZeroTier.",
              "Через сервер задержка примерно равна твоему пингу плюс пингу напарника: будет лагать. " +
              "Лучше режим LAN через Radmin VPN или ZeroTier.",
              "Par le serveur, le délai vaut à peu près ton ping plus celui du partenaire : ça va ramer. " +
              "Mieux : LAN avec Radmin VPN ou ZeroTier.",
              "Über den Server ist die Verzögerung etwa dein Ping plus der des Partners: das wird ruckeln. " +
              "Besser: LAN mit Radmin VPN oder ZeroTier.",
              "A través del servidor el retraso es más o menos tu ping más el del compañero: habrá lag. " +
              "Mejor: LAN con Radmin VPN o ZeroTier.",
              "Tramite il server il ritardo è circa il tuo ping più quello del compagno: ci sarà lag. " +
              "Meglio: LAN con Radmin VPN o ZeroTier.");
            a("Through the server the delay is about your ping plus the partner's: playable.",
              "Через сервер задержка примерно равна твоему пингу плюс пингу напарника: играть можно.",
              "Par le serveur, le délai vaut à peu près ton ping plus celui du partenaire : jouable.",
              "Über den Server ist die Verzögerung etwa dein Ping plus der des Partners: spielbar.",
              "A través del servidor el retraso es más o menos tu ping más el del compañero: se puede jugar.",
              "Tramite il server il ritardo è circa il tuo ping più quello del compagno: giocabile.");
            a("Key copied. Keep it secret: it owns your name",
              "Ключ скопирован. Никому не давай: он владеет твоим ником",
              "Clé copiée. Garde-la secrète : elle possède ton nom",
              "Schlüssel kopiert. Halte ihn geheim: ihm gehört dein Name",
              "Clave copiada. Mantenla en secreto: es dueña de tu nombre",
              "Chiave copiata. Tienila segreta: possiede il tuo nome");
            a("Could not copy the key", "Не удалось скопировать ключ", "Impossible de copier la clé",
              "Schlüssel konnte nicht kopiert werden", "No se pudo copiar la clave", "Impossibile copiare la chiave");
            a("The key is your account on the OpenPortroid server, without a password: whoever has it owns your name. " +
              "Copy it to move your name to another PC or to keep it safe. Do not give it to anyone.",
              "Ключ — это твой аккаунт на сервере OpenPortroid, без пароля: у кого ключ, тому и принадлежит ник. " +
              "Скопируй его, чтобы перенести ник на другой ПК или сохранить на всякий случай. Никому не давай.",
              "La clé est ton compte sur le serveur OpenPortroid, sans mot de passe : qui l'a possède ton nom. " +
              "Copie-la pour emporter ton nom sur un autre PC ou la garder en sûreté. Ne la donne à personne.",
              "Der Schlüssel ist dein Konto auf dem OpenPortroid-Server, ohne Passwort: wer ihn hat, besitzt deinen Namen. " +
              "Kopiere ihn, um deinen Namen auf einen anderen PC mitzunehmen oder ihn aufzubewahren. Gib ihn niemandem.",
              "La clave es tu cuenta en el servidor OpenPortroid, sin contraseña: quien la tenga es dueño de tu nombre. " +
              "Cópiala para llevar tu nombre a otro PC o guardarla a salvo. No se la des a nadie.",
              "La chiave è il tuo account sul server OpenPortroid, senza password: chi la ha possiede il tuo nome. " +
              "Copiala per portare il nome su un altro PC o per conservarla. Non darla a nessuno.");
            a("The clipboard has no key (32 characters 0-9, a-f)",
              "В буфере обмена нет ключа (32 символа 0-9, a-f)",
              "Le presse-papiers ne contient pas de clé (32 caractères 0-9, a-f)",
              "Die Zwischenablage enthält keinen Schlüssel (32 Zeichen 0-9, a-f)",
              "El portapapeles no tiene una clave (32 caracteres 0-9, a-f)",
              "Gli appunti non contengono una chiave (32 caratteri 0-9, a-f)");
            a("This key is already in use", "Этот ключ уже используется", "Cette clé est déjà utilisée",
              "Dieser Schlüssel wird schon verwendet", "Esta clave ya está en uso", "Questa chiave è già in uso");
            a("Key loaded: your name is now the one claimed with it",
              "Ключ загружен: теперь твой ник — тот, что занят с этим ключом",
              "Clé chargée : ton nom est désormais celui pris avec elle",
              "Schlüssel geladen: dein Name ist jetzt der damit belegte",
              "Clave cargada: tu nombre es ahora el reservado con ella",
              "Chiave caricata: il tuo nome è ora quello preso con essa");
            a("Takes a key copied on another PC from the clipboard: your name comes with it. " +
              "The current key is replaced - copy it first if its name matters.",
              "Берёт из буфера обмена ключ, скопированный на другом ПК, вместе с ним приходит твой ник. " +
              "Текущий ключ заменится — сначала скопируй его, если его ник тебе нужен.",
              "Prend dans le presse-papiers une clé copiée sur un autre PC : ton nom vient avec. " +
              "La clé actuelle est remplacée - copie-la d'abord si son nom compte.",
              "Übernimmt einen auf einem anderen PC kopierten Schlüssel aus der Zwischenablage: dein Name kommt mit. " +
              "Der aktuelle Schlüssel wird ersetzt - kopiere ihn zuerst, wenn sein Name dir wichtig ist.",
              "Toma del portapapeles una clave copiada en otro PC: tu nombre viene con ella. " +
              "La clave actual se reemplaza: cópiala antes si su nombre te importa.",
              "Prende dagli appunti una chiave copiata su un altro PC: il tuo nome arriva con essa. " +
              "La chiave attuale viene sostituita: copiala prima se il suo nome ti interessa.");
            a("The name your partner sees (up to 15 characters). Empty: the computer's name.",
              "Имя, которое видит напарник (до 15 символов). Пусто — имя компьютера.",
              "Le nom que voit votre partenaire (15 caractères max.). Vide : le nom de l'ordinateur.",
              "Der Name, den dein Partner sieht (bis zu 15 Zeichen). Leer: der Name des Computers.",
              "El nombre que ve tu compañero (hasta 15 caracteres). Vacío: el nombre del equipo.",
              "Il nome che vede il tuo compagno (fino a 15 caratteri). Vuoto: il nome del computer.");
            a("Network", "Сеть", "Réseau", "Netzwerk", "Red", "Rete");
            a("Both players select OpenPortroid and choose different player names. Start online co-op in Campaign and invite your partner by name. No VPN or port forwarding needed.",
              "Оба игрока выбирают OpenPortroid и указывают разные имена. В кампании начните совместную игру по сети и пригласите напарника по имени. VPN и проброс портов не нужны.",
              "Choisissez tous les deux OpenPortroid et des pseudos différents. Lance une partie en coopération en ligne dans la campagne et invite ton partenaire par son pseudo. Pas besoin de VPN ni de redirection de ports.",
              "Wählt beide OpenPortroid und unterschiedliche Spielernamen. Starte eine Online-Koop-Partie in der Kampagne und lade deinen Partner über seinen Namen ein. VPN und Portfreigaben sind nicht nötig.",
              "Ambos jugadores eligen OpenPortroid y nombres distintos. Inicia una partida cooperativa en línea en la campaña e invita a tu compañero por su nombre. No necesitas VPN ni abrir puertos.",
              "Entrambi i giocatori scelgono OpenPortroid e nomi diversi. Avvia una partita cooperativa online nella campagna e invita il tuo compagno per nome. Non servono VPN né porte aperte.");
            a("NETWORK FOR CO-OP AND ONLINE PLAY", "СЕТЬ ДЛЯ КООПЕРАТИВА И ОНЛАЙН-ИГРЫ", "RÉSEAU POUR LA COOP ET LE JEU EN LIGNE",
              "NETZWERK FÜR KOOP UND ONLINE-SPIEL", "RED PARA COOPERATIVO Y JUEGO EN LÍNEA", "RETE PER COOPERATIVA E GIOCO ONLINE");
            a("Server online", "Сервер в сети", "Serveur en ligne", "Server online", "Servidor en línea", "Server online");
            a("Server online, the relay does not answer", "Сервер в сети, но relay не отвечает",
              "Serveur en ligne, le relais ne répond pas", "Server online, das Relay antwortet nicht",
              "Servidor en línea, el relé no responde", "Server online, il relay non risponde");
            a("Server not responding", "Сервер не отвечает", "Le serveur ne répond pas", "Server antwortet nicht",
              "El servidor no responde", "Il server non risponde");
            a("Checking the server…", "Проверка сервера…", "Vérification du serveur…", "Server wird geprüft…",
              "Comprobando el servidor…", "Controllo del server…");
            a("Start Steam before launching the game. Play with friends or join a public lobby. No VPN or port forwarding needed.",
              "Запустите Steam перед игрой. Играйте с друзьями или заходите в открытые лобби. VPN и проброс портов не нужны.",
              "Lance Steam avant le jeu. Joue avec tes amis ou rejoins un salon public. Pas besoin de VPN ni de redirection de ports.",
              "Starte Steam vor dem Spiel. Spiele mit Freunden oder tritt einer öffentlichen Lobby bei. Kein VPN oder Portfreigaben nötig.",
              "Abre Steam antes de iniciar el juego. Juega con amigos o entra en una sala pública. No necesitas VPN ni abrir puertos.",
              "Avvia Steam prima del gioco. Gioca con gli amici o entra in una lobby pubblica. Non servono VPN né porte aperte.");
            a("Both players select Steam. The host starts an online co-op session in Campaign. The other player can join via the Steam friends list or the in-game server list.",
              "Оба игрока выбирают Steam. Хост запускает сетевую совместную игру в кампании. Второй игрок подключается через список друзей Steam или список серверов в игре.",
              "Les deux joueurs choisissent Steam. L’hôte lance une partie en coopération en ligne dans la campagne. L’autre joueur le rejoint via les amis Steam ou la liste des serveurs du jeu.",
              "Beide wählen Steam. Der Host startet eine Online-Koop-Partie in der Kampagne. Der zweite Spieler tritt über die Steam-Freundesliste oder die Serverliste im Spiel bei.",
              "Ambos jugadores eligen Steam. El anfitrión inicia una partida cooperativa en línea en la campaña. El otro jugador se une desde la lista de amigos de Steam o de servidores del juego.",
              "Entrambi i giocatori scelgono Steam. L’host avvia una partita cooperativa online nella campagna. Il secondo giocatore si unisce dalla lista amici di Steam o dalla lista dei server nel gioco.");
            a("The local network or a VPN (Radmin VPN, ZeroTier...). The host is found automatically; " +
              "if it is not, enter its address in the settings.",
              "Локальная сеть или VPN (Radmin VPN, ZeroTier...). Хост находится сам; " +
              "если не нашёлся, впиши его адрес в настройках.",
              "Le réseau local ou un VPN (Radmin VPN, ZeroTier...). L'hôte est trouvé automatiquement ; " +
              "sinon, entre son adresse dans les paramètres.",
              "Das lokale Netz oder ein VPN (Radmin VPN, ZeroTier...). Der Host wird automatisch gefunden; " +
              "sonst gib seine Adresse in den Einstellungen ein.",
              "La red local o una VPN (Radmin VPN, ZeroTier...). El anfitrión se encuentra solo; " +
              "si no, escribe su dirección en los ajustes.",
              "La rete locale o una VPN (Radmin VPN, ZeroTier...). L'host viene trovato da solo; " +
              "altrimenti inserisci il suo indirizzo nelle impostazioni.");
            a("OpenPortroid: play with anyone on the internet through the OpenPortroid server, no VPN or open ports. Steam: Steam friends and lobbies through Steam (Steam must be running), and the local network.",
              "OpenPortroid — игра с кем угодно через интернет через сервер OpenPortroid, без VPN и открытых портов. Steam — друзья и лобби через Steam (Steam должен быть запущен) и локальная сеть.",
              "OpenPortroid : jouer avec n'importe qui sur Internet via le serveur OpenPortroid, sans VPN ni ports ouverts. Steam : les amis et les salons via Steam (Steam doit être lancé), et le réseau local.",
              "OpenPortroid: mit jedem im Internet über den OpenPortroid-Server spielen, ohne VPN oder offene Ports. Steam: Freunde und Lobbys über Steam (Steam muss laufen) und das lokale Netz.",
              "OpenPortroid: jugar con cualquiera por internet a través del servidor OpenPortroid, sin VPN ni puertos abiertos. Steam: amigos y lobbies a través de Steam (Steam debe estar abierto) y la red local.",
              "OpenPortroid: gioca con chiunque su internet tramite il server OpenPortroid, senza VPN né porte aperte. Steam: amici e lobby tramite Steam (Steam deve essere avviato) e la rete locale.");
            a("Host IP", "IP хоста", "IP de l'hôte", "Host-IP", "IP del anfitrión", "IP dell'host");
            a("Leave empty: the host is found automatically on the local network or Radmin VPN. " +
              "Enter an address only if the host is not found, for example over the internet.",
              "Оставьте пустым — хост найдётся сам в локальной сети или Radmin VPN. Вводите адрес, только если хост " +
              "не находится, например через интернет.",
              "Laissez vide : l'hôte est trouvé automatiquement sur le réseau local ou Radmin VPN. Saisissez une " +
              "adresse seulement si l'hôte n'est pas trouvé, par exemple via Internet.",
              "Leer lassen: Der Host wird im lokalen Netz oder in Radmin VPN automatisch gefunden. Eine Adresse nur " +
              "eingeben, wenn der Host nicht gefunden wird, etwa über das Internet.",
              "Déjalo vacío: el anfitrión se encuentra solo en la red local o en Radmin VPN. Escribe una dirección " +
              "solo si no se encuentra, por ejemplo por internet.",
              "Lascia vuoto: l'host viene trovato da solo nella rete locale o in Radmin VPN. Inserisci un indirizzo " +
              "solo se l'host non viene trovato, ad esempio via internet.");
            a("Windows Firewall", "Брандмауэр Windows", "Pare-feu Windows", "Windows-Firewall", "Firewall de Windows",
              "Firewall di Windows");
            a("ALLOW", "РАЗРЕШИТЬ", "AUTORISER", "ZULASSEN", "PERMITIR", "CONSENTI");
            a("Allow incoming connections to the game on every network type (Windows treats Radmin as public). " +
              "Needs administrator rights: Windows will ask to confirm. Done once on both PCs.",
              "Разрешить входящие подключения к игре во всех типах сетей (Radmin Windows считает общественной). " +
              "Нужны права администратора — Windows попросит подтвердить. Делается один раз на обоих ПК.",
              "Autoriser les connexions entrantes vers le jeu sur tous les types de réseau (Windows considère Radmin " +
              "comme public). Nécessite les droits d'administrateur : Windows demandera une confirmation. À faire une " +
              "fois sur les deux PC.",
              "Eingehende Verbindungen zum Spiel in allen Netzwerktypen zulassen (Windows behandelt Radmin als " +
              "öffentlich). Benötigt Administratorrechte: Windows fragt nach. Einmal auf beiden PCs.",
              "Permitir conexiones entrantes al juego en todos los tipos de red (Windows trata Radmin como pública). " +
              "Requiere permisos de administrador: Windows pedirá confirmación. Se hace una vez en ambos PC.",
              "Consenti le connessioni in entrata al gioco su ogni tipo di rete (Windows considera Radmin pubblica). " +
              "Servono i diritti di amministratore: Windows chiederà conferma. Va fatto una volta su entrambi i PC.");
            a("Co-op log", "Лог кооператива", "Journal coop", "Koop-Protokoll", "Registro cooperativo", "Registro cooperativa");
            // The menu names as the game shows them in each language.

            // --- Network: Steam not ready yet ---
            a("Steam is not available yet: it comes in a later version. Until then play online through OpenPortroid.",
              "Steam пока недоступен: он появится в одной из следующих версий. А пока играйте по сети через OpenPortroid.",
              "Steam n'est pas encore disponible : il arrivera dans une prochaine version. En attendant, jouez en ligne via OpenPortroid.",
              "Steam ist noch nicht verfügbar: Es kommt in einer späteren Version. Bis dahin online über OpenPortroid spielen.",
              "Steam aún no está disponible: llegará en una próxima versión. Mientras tanto, juega en línea con OpenPortroid.",
              "Steam non è ancora disponibile: arriverà in una prossima versione. Nel frattempo gioca online con OpenPortroid.");
            a("OpenPortroid: play with anyone on the internet through the OpenPortroid server, no VPN or open ports. Steam is not available yet.",
              "OpenPortroid — игра с кем угодно через интернет через сервер OpenPortroid, без VPN и открытых портов. Steam пока недоступен.",
              "OpenPortroid : jouez avec n'importe qui sur Internet via le serveur OpenPortroid, sans VPN ni ports ouverts. Steam n'est pas encore disponible.",
              "OpenPortroid: Mit jedem im Internet über den OpenPortroid-Server spielen, ohne VPN oder offene Ports. Steam ist noch nicht verfügbar.",
              "OpenPortroid: juega con cualquiera por internet a través del servidor OpenPortroid, sin VPN ni puertos abiertos. Steam aún no está disponible.",
              "OpenPortroid: gioca con chiunque su internet tramite il server OpenPortroid, senza VPN né porte aperte. Steam non è ancora disponibile.");

            // --- Advanced ---
            a("Which build of the game to install. Main needs a processor with AVX2; AVX1 runs on older " +
              "processors (the launcher picks it by itself on the first start); Experimental gets changes first.",
              "Какую сборку игры устанавливать. Основной нужен процессор с AVX2; AVX1 работает на старых процессорах " +
              "(при первом запуске лаунчер выбирает её сам); в Экспериментальной изменения появляются раньше.",
              "Quelle version du jeu installer. Principale demande un processeur avec AVX2 ; AVX1 fonctionne sur les anciens " +
              "processeurs (le lanceur la choisit seul au premier démarrage) ; Expérimentale reçoit les changements en premier.",
              "Welcher Build des Spiels installiert wird. Haupt braucht einen Prozessor mit AVX2; AVX1 läuft auf älteren " +
              "Prozessoren (der Launcher wählt ihn beim ersten Start selbst); Experimentell bekommt Änderungen zuerst.",
              "Qué compilación del juego instalar. Principal necesita un procesador con AVX2; AVX1 funciona en procesadores " +
              "antiguos (el lanzador la elige solo en el primer inicio); Experimental recibe los cambios antes.",
              "Quale build del gioco installare. Principale richiede un processore con AVX2; AVX1 funziona sui processori " +
              "più vecchi (il launcher la sceglie da solo al primo avvio); Sperimentale riceve le modifiche per prima.");
            a("Main", "Основная", "Principale", "Haupt", "Principal", "Principale");
            a("Experimental", "Экспериментальная", "Expérimentale", "Experimentell", "Experimental", "Sperimentale");
            a("No versions available", "Нет доступных версий", "Aucune version disponible", "Keine Versionen verfügbar", "No hay versiones disponibles", "Nessuna versione disponibile");
            a("Incompatible with this CPU", "Несовместимо с этим процессором", "Incompatible avec ce processeur", "Mit dieser CPU inkompatibel", "Incompatible con este procesador", "Non compatibile con questa CPU");
            a("Up to date", "Актуальная", "À jour", "Aktuell", "Al día", "Aggiornato");
            a("GAME VERSIONS", "ВЕРСИИ ИГРЫ", "VERSIONS DU JEU", "SPIELVERSIONEN", "VERSIONES DEL JUEGO", "VERSIONI DEL GIOCO");
            a("CHECK UPDATES", "ПРОВЕРИТЬ ОБНОВЛЕНИЯ", "VÉRIFIER LES MISES À JOUR", "UPDATES PRÜFEN", "BUSCAR ACTUALIZACIONES", "CONTROLLA AGGIORNAMENTI");
            a("Checking releases…", "Проверка релизов…", "Recherche des versions…", "Suche nach Versionen…", "Buscando versiones…", "Ricerca delle versioni…");
            a("Could not check for updates.", "Не удалось проверить обновления.", "Impossible de vérifier les mises à jour.",
              "Updates konnten nicht geprüft werden.", "No se pudieron buscar actualizaciones.", "Impossibile verificare gli aggiornamenti.");
            a("Choose a release channel.", "Выберите канал релизов.", "Choisissez un canal de publication.",
              "Wähle einen Release-Kanal.", "Elige un canal de versiones.", "Scegli un canale di rilascio.");
            a("Installed release unavailable", "Установленный релиз недоступен", "Version installée indisponible",
              "Installierte Version nicht verfügbar", "Versión instalada no disponible", "Versione installata non disponibile");
            a("New releases in other channels", "Новые релизы в других каналах", "Nouvelles versions dans d’autres canaux",
              "Neue Versionen in anderen Kanälen", "Nuevas versiones en otros canales", "Nuove versioni in altri canali");
            a("Stable", "Стабильный", "Stable", "Stabil", "Estable", "Stabile");
            a("Your release was removed. Install {0}?", "Ваш релиз удалён. Установить {0}?", "Votre version a été retirée. Installer {0} ?",
              "Deine Version wurde entfernt. {0} installieren?", "Tu versión se retiró. ¿Instalar {0}?", "La tua versione è stata ritirata. Installare {0}?");
            a("Switch to channel {0} and install {1}?", "Перейти в канал {0} и установить {1}?", "Passer au canal {0} et installer {1} ?",
              "Zum Kanal {0} wechseln und {1} installieren?", "¿Cambiar al canal {0} e instalar {1}?", "Passare al canale {0} e installare {1}?");
            a("Install {0} for the game?", "Установить версию игры {0}?", "Installer la version {0} du jeu ?",
                "Spielversion {0} installieren?", "¿Instalar la versión {0} del juego?", "Installare la versione {0} del gioco?");
            a("Install {0} for the game and launcher?", "Установить игру и лаунчер {0}?", "Installer la version {0} du jeu et du lanceur ?",
              "Spiel und Launcher in Version {0} installieren?", "¿Instalar la versión {0} del juego y del lanzador?", "Installare gioco e launcher alla versione {0}?");
            a("A backup of your saves is made before installation.", "Перед установкой будет создана копия сохранений.",
              "Une copie des sauvegardes sera créée avant l’installation.", "Vor der Installation werden die Spielstände gesichert.",
              "Se guardará una copia de tus partidas antes de instalar.", "Prima dell’installazione verrà eseguito un backup dei salvataggi.");
            a("The launcher restarts after installation.", "После установки лаунчер перезапустится.", "Le lanceur redémarrera après l’installation.",
              "Der Launcher startet nach der Installation neu.", "El lanzador se reiniciará tras la instalación.", "Il launcher si riavvierà dopo l’installazione.");
            a("Try again when the installation folder is available.", "Повторите попытку, когда папка установки станет доступна.",
              "Réessayez quand le dossier d’installation est disponible.", "Versuche es erneut, sobald der Installationsordner verfügbar ist.",
              "Reinténtalo cuando la carpeta de instalación esté disponible.", "Riprova quando la cartella di installazione sarà disponibile.");
            a("Loading release notes…", "Загрузка списка изменений…", "Chargement des notes…", "Versionshinweise werden geladen…", "Cargando las notas…", "Caricamento delle note…");
            a("DOWNGRADE", "ОТКАТИТЬ", "RÉTROGRADER", "ZURÜCKSTUFEN", "VOLVER A ESTA VERSIÓN", "TORNA A QUESTA VERSIONE");
            a("Downgrade the game from {0} to {1}?", "Откатить игру с {0} до {1}?", "Revenir de {0} à {1} ?", "Spiel von {0} auf {1} zurückstufen?", "¿Volver de {0} a {1}?", "Tornare da {0} a {1}?");
            a("UPDATE LAUNCHER TO {0}", "ОБНОВИТЬ ЛАУНЧЕР ДО {0}", "LANCEUR VERS {0}", "LAUNCHER AUF {0}", "ACTUALIZAR LANZADOR A {0}", "AGGIORNA LAUNCHER A {0}");
            a("Update the launcher from {0} to {1}?", "Обновить лаунчер с {0} до {1}?", "Mettre le lanceur à jour de {0} à {1} ?", "Launcher von {0} auf {1} aktualisieren?", "¿Actualizar el lanzador de {0} a {1}?", "Aggiornare il launcher da {0} a {1}?");
            a("Install {0}?", "Установить {0}?", "Installer {0} ?", "{0} installieren?", "¿Instalar {0}?", "Installare {0}?");
            a("Settings and saves are kept.", "Настройки и сохранения сохранятся.", "Les réglages et les sauvegardes sont conservés.", "Einstellungen und Spielstände bleiben erhalten.", "Se conservan los ajustes y las partidas.", "Impostazioni e salvataggi vengono conservati.");
            a("Could not restart the launcher.", "Не удалось перезапустить лаунчер.", "Impossible de redémarrer le lanceur.", "Launcher konnte nicht neu starten.", "No se pudo reiniciar el lanzador.", "Impossibile riavviare il launcher.");
            a("Game version", "Версия игры", "Version du jeu", "Spielversion", "Versión del juego", "Versione del gioco");
            a("The version of the build to install: the latest, or an older one to go back to. " +
              "An older one is not offered for updating; the ! by the version still shows the newer one.",
              "Версия сборки для установки: последняя или более старая, чтобы откатиться. " +
              "На старой версии лаунчер не предлагает обновиться, но ! у версии показывает новую.",
              "La version à installer : la dernière, ou une plus ancienne pour revenir en arrière. " +
              "Une ancienne n'est pas proposée à la mise à jour ; le ! près de la version indique la nouvelle.",
              "Die zu installierende Version: die neueste oder eine ältere, um zurückzugehen. " +
              "Bei einer älteren wird kein Update angeboten; das ! an der Version zeigt die neue.",
              "La versión a instalar: la última o una anterior para volver atrás. " +
              "Con una anterior no se ofrece actualizar; el ! junto a la versión muestra la nueva.",
              "La versione da installare: l'ultima, o una precedente per tornare indietro. " +
              "Con una precedente non viene proposto l'aggiornamento; il ! accanto alla versione mostra la nuova.");
            a("Latest", "Последняя", "Dernière", "Neueste", "Última", "Ultima");
            a("Latest ({0})", "Последняя ({0})", "Dernière ({0})", "Neueste ({0})", "Última ({0})", "Ultima ({0})");
            a("Install the chosen version", "Установить выбранную версию", "Installer la version choisie", "Gewählte Version installieren",
              "Instalar la versión elegida", "Installa la versione scelta");
            a("Download the build and version chosen above and install it over the game program. " +
              "Game files from your disc, settings and saves are kept.",
              "Скачать выбранные выше сборку и версию и установить поверх программы игры. " +
              "Файлы игры с вашего диска, настройки и сохранения останутся.",
              "Télécharger la version choisie ci-dessus et l'installer par-dessus le programme du jeu. " +
              "Les fichiers de votre disque, les paramètres et les sauvegardes sont conservés.",
              "Den oben gewählten Build und die Version laden und über das Spielprogramm installieren. " +
              "Spieldateien von Ihrer Disc, Einstellungen und Spielstände bleiben erhalten.",
              "Descargar la compilación y versión elegidas arriba e instalarlas sobre el programa del juego. " +
              "Se conservan los archivos de tu disco, los ajustes y las partidas.",
              "Scarica la build e la versione scelte sopra e installale sopra il programma del gioco. " +
              "File del tuo disco, impostazioni e salvataggi restano.");
            a("version unknown", "версия неизвестна", "version inconnue", "Version unbekannt", "versión desconocida", "versione sconosciuta");
            a("This build has no versions yet", "У этой сборки пока нет версий", "Cette version n'a encore aucune sortie",
              "Dieser Build hat noch keine Versionen", "Esta compilación aún no tiene versiones", "Questa build non ha ancora versioni");
            a("{0} is already installed", "{0} уже установлена", "{0} est déjà installée", "{0} ist bereits installiert", "{0} ya está instalada",
              "{0} è già installata");
            a("God mode (cheat)", "Бессмертие (чит)", "Mode dieu (triche)", "Gottmodus (Cheat)", "Modo dios (truco)",
              "Modalità dio (trucco)");
            a("Close the launcher", "Закрывать лаунчер", "Fermer le lanceur", "Launcher schließen", "Cerrar el lanzador",
              "Chiudi il launcher");
            a("Close this window once the game has started.", "Закрывать это окно после запуска игры.",
              "Fermer cette fenêtre une fois le jeu lancé.", "Dieses Fenster nach dem Spielstart schließen.",
              "Cerrar esta ventana cuando el juego se haya iniciado.", "Chiudi questa finestra dopo l'avvio del gioco.");
            a("Extra arguments", "Доп. аргументы", "Arguments en plus", "Zusätzliche Argumente", "Argumentos extra",
              "Argomenti extra");
            a("Extra command line arguments for the game, appended at the end (for advanced users).",
              "Дополнительные аргументы командной строки игры, добавляются в конец (для опытных).",
              "Arguments de ligne de commande supplémentaires pour le jeu, ajoutés à la fin (utilisateurs avancés).",
              "Zusätzliche Kommandozeilenargumente für das Spiel, am Ende angehängt (für Fortgeschrittene).",
              "Argumentos de línea de comandos adicionales para el juego, añadidos al final (usuarios avanzados).",
              "Argomenti aggiuntivi della riga di comando per il gioco, aggiunti alla fine (utenti esperti).");
            a("Game folder", "Папка игры", "Dossier du jeu", "Spielordner", "Carpeta del juego", "Cartella del gioco");
            a("OPEN", "ОТКРЫТЬ", "OUVRIR", "ÖFFNEN", "ABRIR", "APRI");
            a("Game not found", "Игра не найдена", "Jeu introuvable", "Spiel nicht gefunden", "Juego no encontrado",
              "Gioco non trovato");
            a("Open the game folder in Explorer (logs, settings, shader cache).",
              "Открыть папку игры в проводнике (логи, настройки, кэш шейдеров).",
              "Ouvrir le dossier du jeu dans l'Explorateur (journaux, paramètres, cache de shaders).",
              "Den Spielordner im Explorer öffnen (Logs, Einstellungen, Shader-Cache).",
              "Abrir la carpeta del juego en el Explorador (registros, ajustes, caché de shaders).",
              "Apri la cartella del gioco in Esplora file (log, impostazioni, cache degli shader).");
            a("Saves", "Сохранения", "Sauvegardes", "Spielstände", "Partidas guardadas", "Salvataggi");
            a("No saves yet: {0}", "Сохранений пока нет: {0}", "Pas encore de sauvegardes : {0}", "Noch keine Spielstände: {0}",
              "Aún no hay partidas guardadas: {0}", "Ancora nessun salvataggio: {0}");
            a("The folder of the saves and achievements (Documents\\ao40recomp).",
              "Папка сохранений и достижений (Documents\\ao40recomp).",
              "Le dossier des sauvegardes et des succès (Documents\\ao40recomp).",
              "Der Ordner der Spielstände und Erfolge (Documents\\ao40recomp).",
              "La carpeta de partidas y logros (Documents\\ao40recomp).",
              "La cartella dei salvataggi e degli obiettivi (Documents\\ao40recomp).");
            a("Game files and DLC", "Файлы игры и DLC", "Fichiers du jeu et DLC", "Spieldateien und DLC",
              "Archivos del juego y DLC", "File del gioco e DLC");
            a("Desktop shortcut", "Ярлык на рабочем столе", "Raccourci sur le bureau", "Desktop-Verknüpfung",
              "Acceso directo", "Collegamento sul desktop");
            a("CREATE", "СОЗДАТЬ", "CRÉER", "ERSTELLEN", "CREAR", "CREA");
            a("Shortcut created on the desktop", "Ярлык создан на рабочем столе", "Raccourci créé sur le bureau",
              "Verknüpfung auf dem Desktop erstellt", "Acceso directo creado en el escritorio", "Collegamento creato sul desktop");
            a("Could not create the shortcut", "Не удалось создать ярлык", "Impossible de créer le raccourci",
              "Verknüpfung konnte nicht erstellt werden", "No se pudo crear el acceso directo", "Impossibile creare il collegamento");
            a("Create an \"Army of Two: The 40th Day\" shortcut on the desktop that starts this launcher.",
              "Создать на рабочем столе ярлык «Army of Two: The 40th Day», запускающий этот лаунчер.",
              "Créer sur le bureau un raccourci « Army of Two: The 40th Day » qui lance ce lanceur.",
              "Eine Verknüpfung „Army of Two: The 40th Day“ auf dem Desktop erstellen, die diesen Launcher startet.",
              "Crear en el escritorio un acceso directo «Army of Two: The 40th Day» que abre este lanzador.",
              "Crea sul desktop un collegamento «Army of Two: The 40th Day» che avvia questo launcher.");
            a("Game path", "Путь к игре", "Chemin du jeu", "Spielpfad", "Ruta del juego", "Percorso del gioco");
            a("CHANGE", "ИЗМЕНИТЬ", "CHANGER", "ÄNDERN", "CAMBIAR", "CAMBIA");
            a("Point to ao40recomp.exe by hand if the launcher is not in the game folder.",
              "Указать ao40recomp.exe вручную, если лаунчер лежит не в папке игры.",
              "Indiquer ao40recomp.exe manuellement si le lanceur n'est pas dans le dossier du jeu.",
              "ao40recomp.exe von Hand wählen, wenn der Launcher nicht im Spielordner liegt.",
              "Indicar ao40recomp.exe a mano si el lanzador no está en la carpeta del juego.",
              "Indica ao40recomp.exe a mano se il launcher non è nella cartella del gioco.");
            a("Launcher settings", "Настройки лаунчера", "Paramètres du lanceur", "Launcher-Einstellungen",
              "Ajustes del lanzador", "Impostazioni launcher");
            a("RESET", "СБРОСИТЬ", "RÉINITIALISER", "ZURÜCKSETZEN", "RESTABLECER", "RIPRISTINA");
            a("Settings reset to defaults", "Настройки сброшены", "Paramètres réinitialisés", "Einstellungen zurückgesetzt",
              "Ajustes restablecidos", "Impostazioni ripristinate");
            a("Return every launcher setting to its default. Game files are not changed.",
              "Вернуть все настройки лаунчера к значениям по умолчанию. Файлы игры не меняются.",
              "Remettre tous les paramètres du lanceur par défaut. Les fichiers du jeu ne sont pas modifiés.",
              "Alle Launcher-Einstellungen auf Standard zurücksetzen. Die Spieldateien bleiben unverändert.",
              "Devolver todos los ajustes del lanzador a sus valores predeterminados. Los archivos del juego no cambian.",
              "Riporta ogni impostazione del launcher al valore predefinito. I file del gioco non cambiano.");

            // --- Messages ---
            a("Where is ao40recomp.exe?", "Где ao40recomp.exe?", "Où se trouve ao40recomp.exe ?",
              "Wo ist ao40recomp.exe?", "¿Dónde está ao40recomp.exe?", "Dov'è ao40recomp.exe?");
            a("Programs", "Программы", "Programmes", "Programme", "Programas", "Programmi");
            a("Set the game path first", "Сначала укажите путь к игре", "Indiquez d'abord le chemin du jeu",
              "Zuerst den Spielpfad festlegen", "Primero indica la ruta del juego", "Prima indica il percorso del gioco");
            a("Done: incoming connections to the game are allowed", "Готово: входящие подключения к игре разрешены",
              "Terminé : les connexions entrantes vers le jeu sont autorisées",
              "Fertig: Eingehende Verbindungen zum Spiel sind zugelassen",
              "Hecho: se permiten las conexiones entrantes al juego",
              "Fatto: le connessioni in entrata al gioco sono consentite");
            a("Failed (the administrator prompt has to be confirmed)", "Не вышло (нужно подтвердить запрос администратора)",
              "Échec (la demande d'administrateur doit être confirmée)",
              "Fehlgeschlagen (die Administratorabfrage muss bestätigt werden)",
              "Error (hay que confirmar la solicitud de administrador)",
              "Non riuscito (bisogna confermare la richiesta di amministratore)");
            a("The game is already running", "Игра уже запущена", "Le jeu est déjà lancé", "Das Spiel läuft bereits",
              "El juego ya está en marcha", "Il gioco è già in esecuzione");
            a("Could not start the game: {0}", "Не удалось запустить игру: {0}", "Impossible de lancer le jeu : {0}",
              "Spiel konnte nicht gestartet werden: {0}", "No se pudo iniciar el juego: {0}", "Impossibile avviare il gioco: {0}");
            a("Host found: {0} - joining", "Хост найден: {0} — подключаемся", "Hôte trouvé : {0} - connexion",
              "Host gefunden: {0} - verbinde", "Anfitrión encontrado: {0} - uniéndose", "Host trovato: {0} - connessione");
            a("No host found - hosting a game", "Хост не найден — создаём игру", "Aucun hôte trouvé - vous hébergez la partie",
              "Kein Host gefunden - du hostest das Spiel", "Ningún anfitrión - creas la partida", "Nessun host trovato - ospiti la partita");

            // --- Installation ---
            a("GAME INSTALLATION", "УСТАНОВКА ИГРЫ", "INSTALLATION DU JEU", "SPIELINSTALLATION", "INSTALACIÓN DEL JUEGO",
              "INSTALLAZIONE DEL GIOCO");
            a("INSTALLATION FILES", "ФАЙЛЫ ДЛЯ УСТАНОВКИ", "FICHIERS D’INSTALLATION", "INSTALLATIONSDATEIEN",
              "ARCHIVOS DE INSTALACIÓN", "FILE DI INSTALLAZIONE");
            a("Use your own Xbox 360 copy of Army of Two: The 40th Day and Title Update 3.",
              "Используйте свою копию Army of Two: The 40th Day для Xbox 360 и обновление Title Update 3.",
              "Utilisez votre copie Xbox 360 d’Army of Two: The 40th Day et la mise à jour Title Update 3.",
              "Verwende deine Xbox-360-Kopie von Army of Two: The 40th Day und Title Update 3.",
              "Usa tu copia de Army of Two: The 40th Day para Xbox 360 y la actualización Title Update 3.",
              "Usa la tua copia Xbox 360 di Army of Two: The 40th Day e l’aggiornamento Title Update 3.");
            a("READY TO INSTALL", "ГОТОВО К УСТАНОВКЕ", "PRÊT À INSTALLER", "BEREIT ZUR INSTALLATION",
              "LISTO PARA INSTALAR", "PRONTO PER L’INSTALLAZIONE");
            a("{0} free on {1}", "Свободно {0} на {1}", "{0} libres sur {1}", "{0} frei auf {1}",
              "{0} libres en {1}", "{0} liberi su {1}");
            a("Game", "Игра", "Jeu", "Spiel", "Juego", "Gioco");
            a("game", "игра", "jeu", "Spiel", "juego", "gioco");
            a("installed", "установлено", "installé", "installiert", "instalado", "installato");
            a("not chosen - a disc image (.iso) or the game folder", "не выбрано — образ диска (.iso) или папка игры",
              "non choisi - une image disque (.iso) ou le dossier du jeu",
              "nicht gewählt - ein Disc-Image (.iso) oder der Spielordner",
              "sin elegir - una imagen de disco (.iso) o la carpeta del juego",
              "non scelto - un'immagine disco (.iso) o la cartella del gioco");
            a("Downloadable content (DLC)", "Загружаемый контент (DLC)", "Contenu téléchargeable (DLC)", "Zusatzinhalte (DLC)",
              "Contenido descargable (DLC)", "Contenuti scaricabili (DLC)");
            a("packages installed: {0}", "установлено пакетов: {0}", "paquets installés : {0}", "installierte Pakete: {0}",
              "paquetes instalados: {0}", "pacchetti installati: {0}");
            a("none chosen - can be added later", "не выбрано — можно добавить позже", "aucun choisi - ajoutable plus tard",
              "nichts gewählt - später möglich", "nada elegido - se puede añadir después", "nessuno scelto - si può aggiungere dopo");
            a("created after installation", "создаётся после установки", "créé après l'installation",
              "wird nach der Installation erstellt", "se crea tras la instalación", "creato dopo l'installazione");
            a("CHOOSE", "ВЫБРАТЬ", "CHOISIR", "WÄHLEN", "ELEGIR", "SCEGLI");
            a("ADD", "ДОБАВИТЬ", "AJOUTER", "HINZUFÜGEN", "AÑADIR", "AGGIUNGI");
            a("CANCELLING…", "ОТМЕНА…", "ANNULATION…", "ABBRUCH…", "CANCELANDO…", "ANNULLAMENTO…");
            a("CANCEL", "ОТМЕНИТЬ", "ANNULER", "ABBRECHEN", "CANCELAR", "ANNULLA");
            a("EVERYTHING IS INSTALLED", "ВСЁ УСТАНОВЛЕНО", "TOUT EST INSTALLÉ", "ALLES INSTALLIERT", "TODO INSTALADO",
              "TUTTO INSTALLATO");
            a("Added: {0}", "Добавлено: {0}", "Ajouté : {0}", "Hinzugefügt: {0}", "Añadido: {0}", "Aggiunto: {0}");
            a("Army of Two: The 40th Day game image (Xbox 360)", "Образ игры Army of Two: The 40th Day (Xbox 360)", "Image du jeu Army of Two: The 40th Day (Xbox 360)",
              "Spiel-Image von Army of Two: The 40th Day (Xbox 360)", "Imagen del juego Army of Two: The 40th Day (Xbox 360)",
              "Immagine del gioco Army of Two: The 40th Day (Xbox 360)");
            a("Disc image", "Образ диска", "Image disque", "Disc-Image", "Imagen de disco", "Immagine disco");
            a("Extracted game", "Распакованная игра", "Jeu extrait", "Entpacktes Spiel", "Juego extraído", "Gioco estratto");
            a("All files", "Все файлы", "Tous les fichiers", "Alle Dateien", "Todos los archivos", "Tutti i file");
            a("DLC packages", "Пакеты DLC", "Paquets DLC", "DLC-Pakete", "Paquetes DLC", "Pacchetti DLC");
            a("Preparing", "Подготовка", "Préparation", "Vorbereitung", "Preparando", "Preparazione");
            a("Checking selected files", "Проверка выбранных файлов", "Vérification des fichiers sélectionnés",
              "Ausgewählte Dateien werden geprüft", "Comprobando los archivos seleccionados", "Verifica dei file selezionati");
            a("Installation cancelled", "Установка отменена", "Installation annulée", "Installation abgebrochen",
              "Instalación cancelada", "Installazione annullata");
            a("Game installed, shortcut created on the desktop", "Игра установлена, ярлык создан на рабочем столе",
              "Jeu installé, raccourci créé sur le bureau", "Spiel installiert, Verknüpfung auf dem Desktop erstellt",
              "Juego instalado, acceso directo creado en el escritorio", "Gioco installato, collegamento creato sul desktop");
            a("Installation complete", "Установка завершена", "Installation terminée", "Installation abgeschlossen",
              "Instalación completada", "Installazione completata");
            a("Copy the chosen files. After that the game runs without the image.",
              "Скопировать выбранные файлы. После этого игра работает без образа.",
              "Copier les fichiers choisis. Ensuite, le jeu fonctionne sans l'image.",
              "Die gewählten Dateien kopieren. Danach läuft das Spiel ohne das Image.",
              "Copiar los archivos elegidos. Después el juego funciona sin la imagen.",
              "Copia i file scelti. Dopo il gioco funziona senza l'immagine.");
            a("Checking the game version", "Проверка версии игры", "Vérification de la version du jeu", "Prüfe die Spielversion",
              "Comprobando la versión del juego", "Verifica della versione del gioco");
            a("Copying the game files", "Копирование файлов игры", "Copie des fichiers du jeu", "Kopiere Spieldateien",
              "Copiando los archivos del juego", "Copia dei file del gioco");
            a("Extracting the game", "Распаковка игры", "Extraction du jeu", "Entpacke das Spiel", "Extrayendo el juego",
              "Estrazione del gioco");

            // --- Installation errors ---
            a("the disc image is damaged", "образ диска повреждён", "l'image disque est endommagée", "das Disc-Image ist beschädigt",
              "la imagen de disco está dañada", "l'immagine disco è danneggiata");
            a("the package is damaged", "пакет повреждён", "le paquet est endommagé", "das Paket ist beschädigt",
              "el paquete está dañado", "il pacchetto è danneggiato");
            a("file not found", "файл не найден", "fichier introuvable", "Datei nicht gefunden", "archivo no encontrado",
              "file non trovato");
            a("{0}: no game on this disc (default.xex)", "{0}: на этом диске нет игры (default.xex)",
              "{0} : aucun jeu sur ce disque (default.xex)", "{0}: kein Spiel auf dieser Disc (default.xex)",
              "{0}: no hay juego en este disco (default.xex)", "{0}: nessun gioco su questo disco (default.xex)");
            a("{0}: this package belongs to another game ({1})", "{0}: этот пакет от другой игры ({1})",
              "{0} : ce paquet appartient à un autre jeu ({1})", "{0}: dieses Paket gehört zu einem anderen Spiel ({1})",
              "{0}: este paquete es de otro juego ({1})", "{0}: questo pacchetto appartiene a un altro gioco ({1})");
            a("Not enough space on {0}: {1} needed, {2} free", "Недостаточно места на {0}: нужно {1}, свободно {2}",
              "Espace insuffisant sur {0} : {1} nécessaires, {2} libres", "Nicht genug Platz auf {0}: {1} nötig, {2} frei",
              "No hay espacio suficiente en {0}: se necesitan {1}, libres {2}", "Spazio insufficiente su {0}: servono {1}, liberi {2}");
            a("The game files are not installed: choose a game image", "Файлы игры не установлены: выберите образ игры",
              "Les fichiers du jeu ne sont pas installés : choisissez une image du jeu",
              "Die Spieldateien sind nicht installiert: wähle ein Spiel-Image",
              "Los archivos del juego no están instalados: elige una imagen del juego",
              "I file del gioco non sono installati: scegli un'immagine del gioco");
            a("choose the game first", "сначала выберите игру", "choisissez d'abord le jeu", "zuerst das Spiel wählen",
              "elige primero el juego", "scegli prima il gioco");

            // --- Uninstall, confirmations ---
            a("OK", "OK", "OK", "OK", "Aceptar", "OK");
            a("DELETE", "УДАЛИТЬ", "SUPPRIMER", "LÖSCHEN", "ELIMINAR", "ELIMINA");
            a("Uninstall the game", "Удалить игру", "Désinstaller le jeu", "Spiel deinstallieren", "Desinstalar el juego", "Disinstalla il gioco");
            a("UNINSTALL", "УДАЛИТЬ", "DÉSINSTALLER", "DEINSTALLIEREN", "DESINSTALAR", "DISINSTALLA");
            a("UNINSTALL THE GAME", "УДАЛЕНИЕ ИГРЫ", "DÉSINSTALLER LE JEU", "SPIEL DEINSTALLIEREN", "DESINSTALAR EL JUEGO", "DISINSTALLA IL GIOCO");
            a("Delete the installed game files (the assets folder). Saves are kept unless you choose otherwise.",
              "Удалить установленные файлы игры (папку assets). Сохранения остаются, если не выбрать иное.",
              "Supprimer les fichiers du jeu installés (le dossier assets). Les sauvegardes sont conservées, sauf choix contraire.",
              "Die installierten Spieldateien löschen (den Ordner assets). Spielstände bleiben, außer du wählst es anders.",
              "Eliminar los archivos del juego instalados (la carpeta assets). Las partidas se conservan salvo que elijas lo contrario.",
              "Elimina i file del gioco installati (la cartella assets). I salvataggi restano, salvo diversa scelta.");
            a("The game files will be deleted from {0} ({1}). To play again, install the game from your copy. Downloadable content stays in Documents.",
              "Файлы игры будут удалены из {0} ({1}). Чтобы снова играть, установите игру из своей копии. Дополнения (DLC) остаются в «Документах».",
              "Les fichiers du jeu seront supprimés de {0} ({1}). Pour rejouer, installez le jeu depuis votre copie. Les DLC restent dans Documents.",
              "Die Spieldateien werden aus {0} gelöscht ({1}). Um wieder zu spielen, installiere das Spiel aus deiner Kopie. Die DLC bleiben in Dokumente.",
              "Los archivos del juego se eliminarán de {0} ({1}). Para volver a jugar, instala el juego desde tu copia. Los DLC se quedan en Documentos.",
              "I file del gioco saranno eliminati da {0} ({1}). Per giocare di nuovo, installa il gioco dalla tua copia. I DLC restano in Documenti.");
            a("Also delete the saves and achievements", "Также удалить сохранения и достижения", "Supprimer aussi les sauvegardes et les succès",
              "Auch die Spielstände und Erfolge löschen", "Eliminar también las partidas y los logros", "Elimina anche i salvataggi e gli obiettivi");
            a("Could not delete everything: {0}", "Удалить всё не удалось: {0}", "Impossible de tout supprimer : {0}",
              "Nicht alles konnte gelöscht werden: {0}", "No se pudo eliminar todo: {0}", "Impossibile eliminare tutto: {0}");
            a("The game and the saves are deleted", "Игра и сохранения удалены", "Le jeu et les sauvegardes sont supprimés",
              "Spiel und Spielstände sind gelöscht", "El juego y las partidas se han eliminado", "Gioco e salvataggi eliminati");
            a("The game is uninstalled, the saves are kept", "Игра удалена, сохранения остались", "Le jeu est désinstallé, les sauvegardes sont conservées",
              "Das Spiel ist deinstalliert, die Spielstände bleiben", "El juego se ha desinstalado, las partidas se conservan", "Gioco disinstallato, i salvataggi restano");

            // --- Unlock All ---

            // --- Achievements tab, time played ---
            a("ACHIEVEMENTS", "ДОСТИЖЕНИЯ", "SUCCÈS", "ERFOLGE", "LOGROS", "OBIETTIVI");
            a("STORY", "СЮЖЕТ", "HISTOIRE", "STORY", "HISTORIA", "STORIA");
            a("COMBAT", "БОЙ", "COMBAT", "KAMPF", "COMBATE", "COMBATTIMENTO");
            a("CO-OP", "НАПАРНИК", "COOP", "KOOP", "COOPERATIVO", "COOPERATIVA");
            a("CHOICES", "ВЫБОР", "CHOIX", "ENTSCHEIDUNGEN", "DECISIONES", "SCELTE");
            a("COLLECTION", "КОЛЛЕКЦИЯ", "COLLECTION", "SAMMLUNG", "COLECCIÓN", "COLLEZIONE");
            a("VERSUS", "ПРОТИВОСТОЯНИЕ", "VERSUS", "VERSUS", "VERSUS", "VERSUS");
            a("CHAPTERS OF DECEIT", "CHAPTERS OF DECEIT", "CHAPTERS OF DECEIT", "CHAPTERS OF DECEIT", "CHAPTERS OF DECEIT", "CHAPTERS OF DECEIT");
            a("OTHER", "ДРУГИЕ", "AUTRES", "WEITERE", "OTROS", "ALTRI");
            a("{0} of {1} unlocked, {2} of {3} G", "Получено {0} из {1}, {2} из {3} G", "{0} sur {1} débloqués, {2} sur {3} G",
              "{0} von {1} freigeschaltet, {2} von {3} G", "{0} de {1} desbloqueados, {2} de {3} G", "{0} di {1} sbloccati, {2} di {3} G");
            a("Unlock notices", "Уведомления о достижениях", "Notifications de succès", "Erfolgsbenachrichtigungen", "Avisos de logros", "Notifiche degli obiettivi");
            a("Show an in-game notice with a sound when an achievement unlocks. When off, achievements still unlock, just silently.",
              "Показывать в игре уведомление со звуком при получении достижения. Если выключено, достижения всё равно открываются, но без уведомления.",
              "Afficher une notification sonore dans le jeu quand un succès est débloqué. Désactivé : les succès se débloquent quand même, en silence.",
              "Im Spiel eine Meldung mit Ton zeigen, wenn ein Erfolg freigeschaltet wird. Aus: Erfolge werden trotzdem freigeschaltet, nur still.",
              "Mostrar un aviso con sonido en el juego al desbloquear un logro. Desactivado: los logros se desbloquean igual, en silencio.",
              "Mostra nel gioco una notifica con suono quando si sblocca un obiettivo. Disattivato: gli obiettivi si sbloccano comunque, in silenzio.");
            a("Reset achievements", "Сбросить достижения", "Réinitialiser les succès", "Erfolge zurücksetzen", "Restablecer logros", "Azzera obiettivi");
            a("Lock every achievement again. Saves and game progress stay as they are; the old list is kept as a copy next to it.",
              "Снова закрыть все достижения. Сохранения и прогресс в игре не меняются; старый список остаётся копией рядом.",
              "Verrouiller à nouveau tous les succès. Les sauvegardes et la progression ne changent pas ; l'ancienne liste est gardée en copie à côté.",
              "Alle Erfolge wieder sperren. Spielstände und Fortschritt bleiben unverändert; die alte Liste bleibt als Kopie daneben.",
              "Volver a bloquear todos los logros. Las partidas y el progreso no cambian; la lista anterior queda como copia al lado.",
              "Blocca di nuovo tutti gli obiettivi. Salvataggi e progressi non cambiano; il vecchio elenco resta come copia accanto.");
            a("RESET ACHIEVEMENTS", "СБРОС ДОСТИЖЕНИЙ", "RÉINITIALISER LES SUCCÈS", "ERFOLGE ZURÜCKSETZEN", "RESTABLECER LOGROS", "AZZERA OBIETTIVI");
            a("Every achievement will be locked again. The old list is kept as a copy in Documents\\ao40recomp\\achievements.",
              "Все достижения снова станут закрытыми. Старый список останется копией в Documents\\ao40recomp\\achievements.",
              "Tous les succès seront de nouveau verrouillés. L'ancienne liste est gardée en copie dans Documents\\ao40recomp\\achievements.",
              "Alle Erfolge werden wieder gesperrt. Die alte Liste bleibt als Kopie in Documents\\ao40recomp\\achievements.",
              "Todos los logros volverán a bloquearse. La lista anterior queda como copia en Documents\\ao40recomp\\achievements.",
              "Tutti gli obiettivi saranno di nuovo bloccati. Il vecchio elenco resta come copia in Documents\\ao40recomp\\achievements.");
            a("Achievements reset", "Достижения сброшены", "Succès réinitialisés", "Erfolge zurückgesetzt", "Logros restablecidos", "Obiettivi azzerati");
            a("Could not reset the achievements", "Не удалось сбросить достижения", "Impossible de réinitialiser les succès",
              "Erfolge konnten nicht zurückgesetzt werden", "No se pudieron restablecer los logros", "Impossibile azzerare gli obiettivi");
            a("Earned {0}", "Получено {0}", "Obtenu le {0}", "Erhalten am {0}", "Conseguido el {0}", "Ottenuto il {0}");
            a("Hidden description. Click to show it.", "Описание скрыто. Нажмите, чтобы открыть.", "Description masquée. Cliquez pour l'afficher.",
              "Beschreibung verborgen. Zum Anzeigen klicken.", "Descripción oculta. Haz clic para verla.", "Descrizione nascosta. Fai clic per vederla.");
            a("Click to hide the description again.", "Нажмите, чтобы снова скрыть описание.", "Cliquez pour masquer à nouveau la description.",
              "Zum erneuten Verbergen klicken.", "Haz clic para ocultarla de nuevo.", "Fai clic per nasconderla di nuovo.");
            a("The achievement list is read from the game's files. Start the game once to see it here.",
              "Список достижений берётся из файлов игры: запустите игру один раз, чтобы он появился здесь.",
              "La liste des succès vient des fichiers du jeu : lancez le jeu une fois pour la voir ici.",
              "Die Liste der Erfolge stammt aus den Spieldateien: Starte das Spiel einmal, um sie hier zu sehen.",
              "La lista de logros se lee de los archivos del juego: inicia el juego una vez para verla aquí.",
              "L'elenco degli obiettivi viene dai file del gioco: avvia il gioco una volta per vederlo qui.");
            a("Time played: {0}", "Время в игре: {0}", "Temps de jeu : {0}", "Spielzeit: {0}", "Tiempo de juego: {0}", "Tempo di gioco: {0}");
            a("{0} h", "{0} ч", "{0} h", "{0} Std.", "{0} h", "{0} h");
            a("{0} min", "{0} мин", "{0} min", "{0} Min.", "{0} min", "{0} min");

            // --- The 40th Day: controls ---
            a("Reload / pick up a weapon (X)", "Перезарядка / подобрать оружие (X)", "Recharger / ramasser une arme (X)",
              "Nachladen / Waffe aufheben (X)", "Recargar / recoger un arma (X)", "Ricarica / raccogli un'arma (X)");
            a("Action / roll / cover / confirm (A)", "Действие / перекат / укрытие / выбор (A)", "Action / roulade / couverture / valider (A)",
              "Aktion / Rolle / Deckung / bestätigen (A)", "Acción / rodar / cobertura / confirmar (A)", "Azione / capriola / copertura / conferma (A)");
            a("Melee / back (B)", "Ближний бой / назад (B)", "Corps à corps / retour (B)", "Nahkampf / zurück (B)",
              "Cuerpo a cuerpo / atrás (B)", "Corpo a corpo / indietro (B)");
            a("Cycle guns / customize (Y)", "Смена оружия / настройка (Y)", "Changer d'arme / personnaliser (Y)",
              "Waffe wechseln / anpassen (Y)", "Cambiar arma / personalizar (Y)", "Cambia arma / personalizza (Y)");
            a("Partner orders (LB)", "Приказы напарнику (LB)", "Ordres au partenaire (LB)", "Partner-Befehle (LB)",
              "Órdenes al compañero (LB)", "Ordini al partner (LB)");
            a("Grenade (RB)", "Граната (RB)", "Grenade (RB)", "Granate (RB)", "Granada (RB)", "Granata (RB)");
            a("A: action / roll / cover", "A: действие / перекат / укрытие", "A : action / roulade / couverture",
              "A: Aktion / Rolle / Deckung", "A: acción / rodar / cobertura", "A: azione / capriola / copertura");
            a("B: melee / back", "B: ближний бой / назад", "B : corps à corps / retour", "B: Nahkampf / zurück",
              "B: cuerpo a cuerpo / atrás", "B: corpo a corpo / indietro");
            a("Y: cycle guns", "Y: смена оружия", "Y : changer d'arme", "Y: Waffe wechseln", "Y: cambiar arma", "Y: cambia arma");
            a("LB: partner orders", "LB: приказы напарнику", "LB : ordres au partenaire", "LB: Partner-Befehle",
              "LB: órdenes al compañero", "LB: ordini al partner");
            a("RB: grenade", "RB: граната", "RB : grenade", "RB: Granate", "RB: granada", "RB: granata");

            // --- The 40th Day: settings ---
            a("Language of the game and this launcher. Auto follows the language of Windows.",
              "Язык игры и лаунчера. Авто — язык Windows.",
              "Langue du jeu et de ce lanceur. Auto suit la langue de Windows.",
              "Sprache des Spiels und dieses Launchers. Auto folgt der Sprache von Windows.",
              "Idioma del juego y de este lanzador. Auto sigue el idioma de Windows.",
              "Lingua del gioco e di questo launcher. Auto segue la lingua di Windows.");
            a("The player takes no damage. Single player only.",
              "Игрок не получает урона. Только в одиночной игре.",
              "Le joueur ne subit aucun dégât. Solo uniquement.",
              "Der Spieler nimmt keinen Schaden. Nur im Einzelspieler.",
              "El jugador no recibe daño. Solo en un jugador.",
              "Il giocatore non subisce danni. Solo in giocatore singolo.");
            a("Install the game from your own disc image, or add downloadable content (DLC).",
              "Установить игру из своего образа диска или добавить загружаемый контент (DLC).",
              "Installer le jeu depuis votre image disque ou ajouter du contenu téléchargeable (DLC).",
              "Das Spiel aus Ihrem Disc-Image installieren oder Zusatzinhalte (DLC) hinzufügen.",
              "Instalar el juego desde tu imagen de disco o añadir contenido descargable (DLC).",
              "Installa il gioco dalla tua immagine disco o aggiungi contenuti scaricabili (DLC).");
            a("Adjusts how fast the turret turns when you move the mouse.",
              "Настраивает скорость поворота турели при движении мышью.",
              "Règle la vitesse de rotation de la tourelle quand tu déplaces la souris.",
              "Legt fest, wie schnell sich das Geschütz bei Mausbewegungen dreht.",
              "Ajusta la velocidad de giro de la torreta al mover el ratón.",
              "Regola la velocità di rotazione della torretta quando muovi il mouse.");
            a("Writes coop_debug.log in the game folder: the online co-op lobby, for investigating connection problems.",
              "Пишет coop_debug.log в папке игры: работа лобби сетевого кооператива, для разбора проблем с подключением.",
              "Écrit coop_debug.log dans le dossier du jeu : le salon de la coop en ligne, pour étudier les problèmes de connexion.",
              "Schreibt coop_debug.log in den Spielordner: die Online-Koop-Lobby, zur Untersuchung von Verbindungsproblemen.",
              "Escribe coop_debug.log en la carpeta del juego: la sala del cooperativo en línea, para investigar problemas de conexión.",
              "Scrive coop_debug.log nella cartella del gioco: la lobby della cooperativa online, per indagare problemi di connessione.");
            a("The role is chosen automatically: on Play the launcher looks for a host on the local network. If one is " +
              "found you join it, otherwise you become the host. The second player presses Play a few seconds after " +
              "the first player's game has started. Then, in the game: Campaign → Online Private Co-op (the host invites, " +
              "the partner accepts with F6) or Online Public Co-op.",
              "Роль выбирается автоматически: по «Играть» лаунчер ищет хост в локальной сети. Если он найден, вы подключаетесь к нему, " +
              "иначе становитесь хостом. Второй игрок нажимает «Играть» через несколько секунд после того, как игра первого запустилась. " +
              "Затем в игре: Кампания → Online Private Co-op (хост приглашает, напарник принимает клавишей F6) или Online Public Co-op.",
              "Le rôle est choisi automatiquement : en appuyant sur Jouer, le lanceur cherche un hôte sur le réseau local. S'il en trouve un, " +
              "vous le rejoignez, sinon vous devenez l'hôte. Le second joueur appuie sur Jouer quelques secondes après le lancement du jeu " +
              "du premier. Puis, dans le jeu : Campagne → Online Private Co-op (l'hôte invite, le partenaire accepte avec F6) ou Online Public Co-op.",
              "Die Rolle wird automatisch gewählt: Bei Spielen sucht der Launcher einen Host im lokalen Netz. Wird einer gefunden, treten Sie " +
              "ihm bei, sonst werden Sie der Host. Der zweite Spieler drückt Spielen einige Sekunden, nachdem das Spiel des ersten gestartet ist. " +
              "Dann im Spiel: Kampagne → Online Private Co-op (der Host lädt ein, der Partner nimmt mit F6 an) oder Online Public Co-op.",
              "El rol se elige automáticamente: al pulsar Jugar, el lanzador busca un anfitrión en la red local. Si lo encuentra, te unes; " +
              "si no, pasas a ser el anfitrión. El segundo jugador pulsa Jugar unos segundos después de que haya arrancado el juego del primero. " +
              "Luego, en el juego: Campaña → Online Private Co-op (el anfitrión invita, el compañero acepta con F6) u Online Public Co-op.",
              "Il ruolo è scelto automaticamente: premendo Gioca il launcher cerca un host nella rete locale. Se lo trova ti unisci, altrimenti " +
              "diventi tu l'host. Il secondo giocatore preme Gioca qualche secondo dopo l'avvio del gioco del primo. Poi, nel gioco: " +
              "Campagna → Online Private Co-op (l'host invita, il partner accetta con F6) o Online Public Co-op.");

            // --- The 40th Day: installation ---
            a("The launcher contains no game files: you need your own copy of Army of Two: The 40th Day for Xbox 360. " +
              "Choose the files below or drop them on this window.",
              "В лаунчере нет файлов игры: нужна ваша собственная копия Army of Two: The 40th Day для Xbox 360. " +
              "Выберите файлы ниже или перетащите их на это окно.",
              "Le lanceur ne contient aucun fichier du jeu : il vous faut votre propre copie d'Army of Two: The 40th Day pour Xbox 360. " +
              "Choisissez les fichiers ci-dessous ou déposez-les sur cette fenêtre.",
              "Der Launcher enthält keine Spieldateien: Sie brauchen Ihre eigene Kopie von Army of Two: The 40th Day für Xbox 360. " +
              "Wählen Sie die Dateien unten oder ziehen Sie sie auf dieses Fenster.",
              "El lanzador no contiene archivos del juego: necesitas tu propia copia de Army of Two: The 40th Day para Xbox 360. " +
              "Elige los archivos abajo o arrástralos a esta ventana.",
              "Il launcher non contiene file del gioco: serve la tua copia di Army of Two: The 40th Day per Xbox 360. " +
              "Scegli i file qui sotto o trascinali su questa finestra.");
            a("Your copy of Army of Two: The 40th Day for Xbox 360: a disc image (.iso), a Games on Demand package or " +
              "default.xex in a folder with the extracted game. The files are copied to the game folder; the image is not needed afterwards.",
              "Ваша копия Army of Two: The 40th Day для Xbox 360: образ диска (.iso), пакет Games on Demand или " +
              "default.xex в папке с распакованной игрой. Файлы копируются в папку игры; образ потом не нужен.",
              "Votre copie d'Army of Two: The 40th Day pour Xbox 360 : une image disque (.iso), un paquet Games on Demand ou " +
              "default.xex dans un dossier avec le jeu extrait. Les fichiers sont copiés dans le dossier du jeu ; l'image n'est plus nécessaire ensuite.",
              "Ihre Kopie von Army of Two: The 40th Day für Xbox 360: ein Disc-Image (.iso), ein Games-on-Demand-Paket oder " +
              "default.xex in einem Ordner mit dem entpackten Spiel. Die Dateien werden in den Spielordner kopiert; das Image wird danach nicht mehr gebraucht.",
              "Tu copia de Army of Two: The 40th Day para Xbox 360: una imagen de disco (.iso), un paquete Games on Demand o " +
              "default.xex en una carpeta con el juego extraído. Los archivos se copian a la carpeta del juego; después la imagen no hace falta.",
              "La tua copia di Army of Two: The 40th Day per Xbox 360: un'immagine disco (.iso), un pacchetto Games on Demand o " +
              "default.xex in una cartella con il gioco estratto. I file vengono copiati nella cartella del gioco; poi l'immagine non serve più.");
            a("Optional: downloadable content packages (on the console: Content\\0000000000000000\\454108D8\\00000002). " +
              "Can be added later. In co-op both players need the same content.",
              "Необязательно: пакеты загружаемого контента (на консоли: Content\\0000000000000000\\454108D8\\00000002). " +
              "Можно добавить позже. В кооперативе у обоих игроков должен быть одинаковый контент.",
              "Facultatif : les paquets de contenu téléchargeable (sur la console : Content\\0000000000000000\\454108D8\\00000002). " +
              "Peut être ajouté plus tard. En coop, les deux joueurs ont besoin du même contenu.",
              "Optional: Zusatzinhalte-Pakete (auf der Konsole: Content\\0000000000000000\\454108D8\\00000002). " +
              "Kann später hinzugefügt werden. Im Koop brauchen beide Spieler dieselben Inhalte.",
              "Opcional: paquetes de contenido descargable (en la consola: Content\\0000000000000000\\454108D8\\00000002). " +
              "Se pueden añadir más tarde. En cooperativo ambos jugadores necesitan el mismo contenido.",
              "Facoltativo: pacchetti di contenuti scaricabili (sulla console: Content\\0000000000000000\\454108D8\\00000002). " +
              "Si possono aggiungere dopo. In cooperativa entrambi i giocatori devono avere gli stessi contenuti.");
            a("Title Update 3, needed: the port is built from the game patched by it, and the DLC needs it. On the console: " +
              "Content\\0000000000000000\\454108D8\\000B0000, or the system cache file TU_12K226O_0000008000000.00000000000O2. " +
              "default.xexp taken out of it works too.",
              "Title Update 3, обязательно: порт собран из игры с этим обновлением, и DLC без него не работает. На консоли: " +
              "Content\\0000000000000000\\454108D8\\000B0000 или файл системного кэша TU_12K226O_0000008000000.00000000000O2. " +
              "Подойдёт и извлечённый из него default.xexp.",
              "Title Update 3, requis : le portage est construit à partir du jeu mis à jour, et les DLC en ont besoin. Sur la console : " +
              "Content\\0000000000000000\\454108D8\\000B0000, ou le fichier du cache système TU_12K226O_0000008000000.00000000000O2. " +
              "Le default.xexp qui en est extrait convient aussi.",
              "Title Update 3, erforderlich: die Portierung basiert auf dem damit aktualisierten Spiel, und die DLC brauchen es. Auf der Konsole: " +
              "Content\\0000000000000000\\454108D8\\000B0000 oder die Systemcache-Datei TU_12K226O_0000008000000.00000000000O2. " +
              "Die daraus entnommene default.xexp geht auch.",
              "Title Update 3, necesaria: el port se hizo a partir del juego actualizado, y los DLC la necesitan. En la consola: " +
              "Content\\0000000000000000\\454108D8\\000B0000, o el archivo de la caché del sistema TU_12K226O_0000008000000.00000000000O2. " +
              "También sirve el default.xexp extraído de ella.",
              "Title Update 3, necessario: il port è basato sul gioco aggiornato, e i DLC ne hanno bisogno. Sulla console: " +
              "Content\\0000000000000000\\454108D8\\000B0000, o il file della cache di sistema TU_12K226O_0000008000000.00000000000O2. " +
              "Va bene anche il default.xexp estratto da esso.");
            a("Title Update 3", "Title Update 3", "Title Update 3", "Title Update 3", "Title Update 3", "Title Update 3");
            a("Title Update 3 package", "Пакет Title Update 3", "Paquet Title Update 3", "Title-Update-3-Paket",
              "Paquete de Title Update 3", "Pacchetto Title Update 3");
            a("not chosen - needed", "не выбрано — обязательно", "non choisi - requis", "nicht gewählt - erforderlich",
              "sin elegir - necesario", "non scelto - necessario");
            a("Title Update 3 is not installed: choose its package", "Title Update 3 не установлен: выберите его пакет",
              "Title Update 3 n'est pas installé : choisissez son paquet", "Title Update 3 ist nicht installiert: wähle sein Paket",
              "Title Update 3 no está instalada: elige su paquete", "Title Update 3 non è installato: scegli il suo pacchetto");
            a("another title update: the port needs Title Update 3 (TU_12K226O_0000008000000.00000000000O2)",
              "другое обновление: порту нужен Title Update 3 (TU_12K226O_0000008000000.00000000000O2)",
              "une autre mise à jour : le portage a besoin de Title Update 3 (TU_12K226O_0000008000000.00000000000O2)",
              "ein anderes Update: die Portierung braucht Title Update 3 (TU_12K226O_0000008000000.00000000000O2)",
              "otra actualización: el port necesita Title Update 3 (TU_12K226O_0000008000000.00000000000O2)",
              "un altro aggiornamento: il port ha bisogno di Title Update 3 (TU_12K226O_0000008000000.00000000000O2)");
            a("Choose the game first, then the DLC","Сначала выберите игру, затем DLC", "Choisissez d'abord le jeu, puis les DLC",
              "Wählen Sie zuerst das Spiel, dann die DLC", "Elige primero el juego y luego los DLC", "Scegli prima il gioco, poi i DLC");
            a("This folder has no extracted game (default.xex and AO3Game)",
              "В этой папке нет распакованной игры (default.xex и AO3Game)",
              "Ce dossier ne contient pas le jeu extrait (default.xex et AO3Game)",
              "Dieser Ordner enthält kein entpacktes Spiel (default.xex und AO3Game)",
              "Esta carpeta no tiene el juego extraído (default.xex y AO3Game)",
              "Questa cartella non contiene il gioco estratto (default.xex e AO3Game)");
            a("This is another game ({0}): Army of Two: The 40th Day for Xbox 360 is needed (454108D8)",
              "Это другая игра ({0}): нужна Army of Two: The 40th Day для Xbox 360 (454108D8)",
              "C'est un autre jeu ({0}) : il faut Army of Two: The 40th Day pour Xbox 360 (454108D8)",
              "Das ist ein anderes Spiel ({0}): Army of Two: The 40th Day für Xbox 360 wird benötigt (454108D8)",
              "Es otro juego ({0}): se necesita Army of Two: The 40th Day para Xbox 360 (454108D8)",
              "È un altro gioco ({0}): serve Army of Two: The 40th Day per Xbox 360 (454108D8)");
            a("This version of the game is not supported: the port is built from the Xbox 360 disc of Army of Two: The 40th Day (media 44388CF4)",
              "Эта версия игры не поддерживается: порт собран из диска Army of Two: The 40th Day для Xbox 360 (media 44388CF4)",
              "Cette version du jeu n'est pas prise en charge : le portage est construit à partir du disque Xbox 360 d'Army of Two: The 40th Day (media 44388CF4)",
              "Diese Spielversion wird nicht unterstützt: die Portierung basiert auf der Xbox-360-Disc von Army of Two: The 40th Day (Media 44388CF4)",
              "Esta versión del juego no es compatible: el port se hizo a partir del disco de Xbox 360 de Army of Two: The 40th Day (media 44388CF4)",
              "Questa versione del gioco non è supportata: il port è basato sul disco Xbox 360 di Army of Two: The 40th Day (media 44388CF4)");
            a("not an Xbox 360 disc image or a DLC package", "это не образ диска Xbox 360 и не пакет DLC",
              "ce n'est ni une image disque Xbox 360 ni un paquet DLC", "kein Xbox-360-Disc-Image und kein DLC-Paket",
              "no es una imagen de disco de Xbox 360 ni un paquete DLC", "non è un'immagine disco Xbox 360 né un pacchetto DLC");
            a("title updates are not used: the port is built from the disc's executable",
              "обновления (Title Update) не используются: порт собран из исполняемого файла с диска",
              "les mises à jour (Title Update) ne sont pas utilisées : le portage est construit à partir de l'exécutable du disque",
              "Title Updates werden nicht verwendet: die Portierung basiert auf der ausführbaren Datei der Disc",
              "las actualizaciones (Title Update) no se usan: el port se hizo a partir del ejecutable del disco",
              "gli aggiornamenti (Title Update) non sono usati: il port è basato sull'eseguibile del disco");
            a("{0} is missing from the game folder: it reads Games on Demand and DLC packages " +
              "(a disc image or an extracted folder does not need it)",
              "В папке игры нет {0}: он читает пакеты Games on Demand и DLC (образу диска и распакованной папке он не нужен)",
              "{0} manque dans le dossier du jeu : il lit les paquets Games on Demand et DLC (une image disque ou un dossier extrait n'en a pas besoin)",
              "{0} fehlt im Spielordner: es liest Games-on-Demand- und DLC-Pakete (ein Disc-Image oder ein entpackter Ordner braucht es nicht)",
              "Falta {0} en la carpeta del juego: lee paquetes Games on Demand y DLC (una imagen de disco o una carpeta extraída no lo necesitan)",
              "Manca {0} nella cartella del gioco: legge i pacchetti Games on Demand e DLC (un'immagine disco o una cartella estratta non ne hanno bisogno)");
            a("The collected diagnostics exceed the upload limit. Try without the dump.", "Собранные данные превышают лимит отправки. Попробуйте без дампа.", "Les données de diagnostic dépassent la limite d’envoi. Réessayez sans le fichier de plantage.", "Die Diagnosedaten überschreiten das Upload-Limit. Versuche es ohne Absturzabbild.", "Los datos de diagnóstico superan el límite de envío. Inténtalo sin el volcado.", "I dati diagnostici superano il limite di invio. Riprova senza il dump.");
            // Problem and crash reports.
            a("Report a problem", "Сообщить о проблеме", "Signaler un problème", "Problem melden", "Informar de un problema", "Segnala un problema");
            a("REPORT A PROBLEM", "ОТЧЁТ ОБ ОШИБКЕ", "SIGNALER UN PROBLÈME", "PROBLEM MELDEN", "INFORMAR ERROR", "SEGNALA PROBLEMA");
            a("REPORT", "ОТПРАВИТЬ", "SIGNALER", "MELDEN", "INFORMAR", "SEGNALA");
            a("Send a problem report with recent logs and optional crash dumps.", "Отправить отчёт с последними логами и, при желании, дампами вылета.", "Envoyer un rapport avec les journaux récents et, au choix, les fichiers de plantage.", "Einen Bericht mit aktuellen Protokollen und optional Absturzabbildern senden.", "Enviar un informe con los registros recientes y, opcionalmente, volcados de fallo.", "Invia una segnalazione con i registri recenti e, facoltativamente, i dump degli arresti.");
            a("The game closed unexpectedly", "Игра завершилась неожиданно", "Le jeu s’est fermé de façon inattendue", "Das Spiel wurde unerwartet beendet", "El juego se cerró inesperadamente", "Il gioco si è chiuso inaspettatamente");
            a("Problem type:", "Тип проблемы:", "Type de problème :", "Art des Problems:", "Tipo de problema:", "Tipo di problema:");
            a("Other problem", "Другая проблема", "Autre problème", "Anderes Problem", "Otro problema", "Altro problema");
            a("Crash", "Вылет", "Plantage", "Absturz", "Cierre inesperado", "Arresto anomalo");
            a("Freeze", "Зависание", "Blocage", "Einfrieren", "Bloqueo", "Blocco");
            a("Network", "Сеть", "Réseau", "Netzwerk", "Red", "Rete");
            a("Graphics", "Графика", "Graphismes", "Grafik", "Gráficos", "Grafica");
            a("Audio", "Звук", "Audio", "Audio", "Audio", "Audio");
            a("Installation", "Установка", "Installation", "Installation", "Instalación", "Installazione");
            a("Describe what happened (optional). Recent game and launcher logs will be collected automatically.", "Опишите проблему (необязательно). Последние логи игры и лаунчера будут собраны автоматически.", "Décrivez le problème (facultatif). Les journaux récents du jeu et du lanceur seront collectés automatiquement.", "Beschreibe das Problem (optional). Aktuelle Protokolle von Spiel und Launcher werden automatisch gesammelt.", "Describe el problema (opcional). Se recopilarán automáticamente los registros recientes del juego y del lanzador.", "Descrivi il problema (facoltativo). I registri recenti del gioco e del launcher saranno raccolti automaticamente.");
            a("Include this crash dump, if available", "Добавить дамп этого вылета, если он доступен", "Inclure le fichier de ce plantage, s’il est disponible", "Absturzabbild hinzufügen, falls vorhanden", "Incluir el volcado de este fallo, si está disponible", "Includi il dump di questo arresto, se disponibile");
            a("Include the latest crash or freeze dump, if available", "Добавить последние дампы вылета и зависания", "Inclure les derniers fichiers de plantage ou de blocage disponibles", "Letzte Absturz- oder Einfrierabbilder hinzufügen, falls vorhanden", "Incluir los últimos volcados de fallo o bloqueo disponibles", "Includi gli ultimi dump di arresto o blocco disponibili");
            a("Logs and dumps may contain personal information. Dumps can contain fragments of memory. Review your message and send only if you agree. Active reports are kept for 90 days; backups may be retained longer.", "Логи и дампы могут содержать личные данные и фрагменты памяти. Нажимая «Отправить», вы соглашаетесь передать их. Отчёты хранятся 90 дней, резервные копии — возможно дольше.", "Les journaux et fichiers de diagnostic peuvent contenir des données personnelles et des fragments de mémoire. En envoyant, vous acceptez leur transmission. Les rapports actifs sont conservés 90 jours ; les sauvegardes peuvent être conservées plus longtemps.", "Protokolle und Abbilder können persönliche Daten und Speicherinhalte enthalten. Mit dem Senden stimmst du der Übertragung zu. Aktive Berichte werden 90 Tage aufbewahrt; Sicherungen möglicherweise länger.", "Los registros y volcados pueden contener datos personales y fragmentos de memoria. Al enviar, aceptas su transmisión. Los informes activos se conservan 90 días; las copias de seguridad pueden conservarse más tiempo.", "I registri e i dump possono contenere dati personali e frammenti di memoria. Inviando, acconsenti alla loro trasmissione. Le segnalazioni attive sono conservate per 90 giorni; i backup potrebbero durare di più.");
            a("Send report", "Отправить", "Envoyer", "Senden", "Enviar", "Invia");
            a("Close report", "Закрыть", "Fermer", "Schließen", "Cerrar", "Chiudi");
            a("Collecting logs and sending…", "Собираем логи и отправляем…", "Collecte et envoi des journaux…", "Protokolle werden gesammelt und gesendet…", "Recopilando y enviando registros…", "Raccolta e invio dei registri…");
            a("Report sent: {0}", "Отчёт отправлен: {0}", "Rapport envoyé : {0}", "Bericht gesendet: {0}", "Informe enviado: {0}", "Segnalazione inviata: {0}");
            a("Report sent. ID: {0}", "Отчёт отправлен. Номер: {0}", "Rapport envoyé. Identifiant : {0}", "Bericht gesendet. Kennung: {0}", "Informe enviado. ID: {0}", "Segnalazione inviata. ID: {0}");
            a("Some large or unreadable files were skipped or shortened: {0}", "Большие или недоступные файлы пропущены или сокращены: {0}", "Certains fichiers volumineux ou illisibles ont été ignorés ou raccourcis : {0}", "Große oder unlesbare Dateien wurden übersprungen oder gekürzt: {0}", "Se omitieron o acortaron algunos archivos grandes o ilegibles: {0}", "Alcuni file troppo grandi o illeggibili sono stati saltati o ridotti: {0}");
            a("Could not send. Check your connection and try again.", "Не удалось отправить. Проверьте подключение и повторите.", "Envoi impossible. Vérifiez votre connexion et réessayez.", "Senden fehlgeschlagen. Prüfe deine Verbindung und versuche es erneut.", "No se pudo enviar. Comprueba la conexión e inténtalo de nuevo.", "Invio non riuscito. Controlla la connessione e riprova.");
            return t;
        }
    }
}
