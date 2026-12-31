import Foundation

enum AppText {
    static let translations: [String: [String: String]] = [
        "en-US": ["app":"TelaViva OLED", "refresh":"Refresh status", "noDisplays":"No controllable displays", "ddcUnavailable":"External display control is unavailable until a supported DDC connection is detected.", "coreUnavailable":"Core service is not linked", "presenceUnavailable":"Presence detection unavailable","brightness":"Brightness", "volume":"Volume", "control.brightness.help":"Adjust this display's brightness.", "control.volume.help":"Adjust this monitor's speaker volume.", "control.protectionBrightness.help":"Choose the brightness used when presence or screensaver protection dims this display.", "unavailable":"unavailable", "controlFailed":"Could not apply; showing confirmed value", "general":"General", "language":"Language", "launch":"Launch at login","launchHelp":"TelaViva opens in the menu bar when you sign in to macOS.","presence":"Dim when no face is detected", "presenceHelp":"Face detection is enabled only when the local detector is available.", "presenceAnySource":"Dim when nobody is detected", "presenceHelpAnySource":"Dims the screens when the presence source reports nobody.","presenceMinBrightness":"Check presence only above brightness", "presenceMinBrightness.forDisplay":"Saved for the monitored display: {0}", "presenceMinBrightnessHelp":"The camera stays off while the monitored display is at or below this brightness. Each display remembers its own value.", "monitored.title":"Monitored display", "monitored.automatic":"Automatic (main external display, otherwise this Mac)", "monitored.help":"The display whose brightness decides whether the camera runs. The choice is remembered by priority, like the camera: when it is not connected, the next remembered display is used.","alwaysOnCamera":"Keep camera on", "alwaysOnCameraHelp":"Keeps the camera on between checks while respecting battery and display sleep pauses. When this is off, the camera still stays on while the app confirms that you left and waits for you to return.", "alwaysOnCameraWarning":"Turn this on if your camera misses faces or reports \"low light\" when it opens for each check. The camera and its light then stay on and use more energy.", "saver":"Dim while the screensaver is active", "saverHelp":"Dims the protected screens while the screensaver is active.", "protectionBrightness":"Protection brightness", "protection.monitor.toggle":"Protect this monitor", "protection.monitor.subtitle":"External monitor · DDC/CI","protection.monitors.title":"Monitors in protection", "protection.monitors.none":"No monitors connected", "protection.monitors.help":"Monitors you turn off are never dimmed by presence or screensaver protection. Support depends on the monitor, cable, dock, hub, adapter and connection path.", "battery":"Suspend presence checks on battery", "batteryHelp":"Pauses the camera while the MacBook is not plugged in.", "check":"Check interval", "checkHelp":"Time between checks while someone is in front of the screen.", "return":"Return check interval", "returnHelp":"Time between checks while the screen is dimmed, to restore brightness quickly.","camera":"Camera", "cameraPicker":"Use default camera", "cameraHelp":"Only requested when a validated local detector exists and protection is on.", "hardwareKeys.title":"Keyboard controls", "hardwareKeys.toggle":"Route brightness, volume, and mute keys to external displays", "hardwareKeys.help":"Brightness keys adjust the external display under the pointer. Volume and mute keys adjust an external display only while it is the Mac's sound output; otherwise macOS controls the sound, for example with headphones. Mute sets the volume to zero and the next press restores it. Requires Accessibility and Input Monitoring access. Step size is set below (1 to 15 points per press); Shift+Option: 1 point.", "hardwareKeys.brightnessStep":"Brightness key step", "hardwareKeys.volumeStep":"Volume key step", "hardwareKeys.requestPermission":"Request Accessibility access","hardwareKeys.accessibility":"Accessibility", "hardwareKeys.inputMonitoring":"Input Monitoring", "hardwareKeys.granted":"Granted", "hardwareKeys.notGranted":"Not granted", "hardwareKeys.requestInputMonitoring":"Request Input Monitoring access","hardwareKeys.status.inputMonitoringRequired":"Input Monitoring access is required for keyboard controls. Grant access, then return to this window.", "hardwareKeys.status.disabled":"Keyboard routing is off", "hardwareKeys.status.enabled":"Keyboard routing is active", "hardwareKeys.status.permissionRequired":"Accessibility access is required. Grant access, then retry.", "hardwareKeys.status.permissionRevoked":"Accessibility access was revoked. Grant access, then retry.", "hardwareKeys.status.listenerUnavailable":"Keyboard controls are unavailable; macOS continues handling the keys.", "settings.tab.general":"General", "settings.tab.keyboard":"Keyboard", "settings.tab.ambient":"Automatic brightness","settings.tab.advanced":"Advanced","settings.tab.about":"About", "settings.tab.protection":"Protection", "protection.section.presence":"Presence checks", "popup.followsBuiltIn":"Follows the MacBook screen","inference.title":"Inference device","inference.help":"Automatic uses validated CoreML and falls back to the CPU if it fails.","inference.discreteHelp":"Neural Engine and GPU choices are preferences; CoreML may still run some operations on the CPU.","inference.auto":"Automatic","inference.autoCoreML":"Automatic (CoreML preference)","inference.ane":"Neural Engine preference","inference.gpu":"GPU preference","inference.cpu":"CPU","inference.kind.integrated":"integrated GPU","inference.kind.discrete":"discrete GPU","inference.missing":"Unavailable device","inference.missingWithId":"Unavailable device: {0}","inference.inUse":"In use: {0}","inference.notDecided":"The device is chosen when detection starts.","inference.notice.unavailable":"The chosen device is not available. Automatic is being used instead.","inference.notice.failed":"The chosen device could not run detection. The CPU is being used instead.","about.update.title":"Updates","about.update.checking":"Checking for updates…","about.update.upToDate":"You have the latest version","about.update.available":"Update available: version {version}","about.update.noRelease":"No release has been published yet","about.update.rateLimited":"GitHub is limiting requests. Try again later.","about.update.failed":"Could not check for updates","about.update.checkNow":"Check for updates","about.update.openRelease":"Open release page", "about.update.auto":"Check for updates automatically", "about.update.autoHelp":"Checks for a new version at most every 6 hours and tells you here. It never installs anything.", "ambient.unavailable.noBuiltInDisplay":"This Mac has no built-in display.", "ambient.unavailable.brightnessNotAdjustable":"This Mac has no built-in display with adjustable brightness.", "ambient.unavailable.apiUnavailable":"The macOS brightness interface is not available on this system.", "ambient.unavailable.displayOffline":"The built-in display is off, asleep or mirrored, for example with the lid closed. Following resumes on its own.", "ambient.unavailable.unknown":"Following the MacBook brightness is not available right now.", "ambient.monitors.title":"External monitors", "ambient.monitors.none":"No external monitors connected", "ambient.status.eligible":"Calibrated", "ambient.status.uncalibrated":"Not calibrated", "ambient.status.unsupported":"Brightness control not supported", "ambient.status.unstable":"Monitor identity not stable", "calibration.points.title":"Calibration points", "calibration.dialog.title":"Calibrate the monitor at %d%%", "calibration.help":"The monitor is now at this brightness. Adjust the MacBook screen until both screens look the same, then click Done to save the point.", "calibration.slider":"MacBook brightness", "calibration.waiting":"Waiting for the monitor to reach this brightness…", "calibration.cancel":"Cancel", "calibration.done":"Done", "calibration.add.label":"Monitor brightness for a new point", "calibration.add.button":"Add point", "calibration.recalibrate":"Calibrate", "calibration.remove":"Remove", "calibration.minPoints":"At least two points are needed to finish the calibration.", "calibration.point.row":"Monitor %d%% → MacBook %d%%", "calibration.notice.autoUnknown":"Automatic brightness could not be checked; the MacBook brightness may drift while you calibrate.", "calibration.notice.autoNotChanged":"Automatic brightness could not be turned off; the MacBook brightness may drift while you calibrate.", "calibration.notice.builtInUnreadable":"The MacBook brightness could not be read, so calibration did not start.", "calibration.notice.builtInWriteFailed":"The MacBook brightness could not be changed, so calibration stopped.", "calibration.notice.builtInUnavailable":"Calibration is not possible while the MacBook screen is off or the lid is closed.", "calibration.notice.protectionActive":"Calibration is unavailable while the built-in screen is protected. It can be done when protection ends.", "calibration.notice.recoveryFailed":"The previous calibration could not be fully restored. Check the MacBook brightness and the automatic brightness setting.", "systemLanguage":"Use system language", "english":"English (US)", "portuguese":"Português (Brasil)", "loginItemFailureTitle":"Could not update launch at login", "loginItemFailure":"TelaViva restored the previous setting. Details:", "ok":"OK", "cameraStatus.ready":"functioning", "cameraStatus.unavailable":"unavailable", "cameraStatus.busy":"no image", "cameraStatus.permission":"permission required", "cameraStatus.error":"error", "cameraStatus.unknown":"unknown", "cameraStatus.disabled":"disabled", "cameraStatus.suspended":"suspended", "cameraStatus.suspended_battery":"suspended on battery", "cameraStatus.suspended_power_unknown":"waiting for power status", "cameraStatus.suspended_no_monitor":"no compatible monitor", "cameraStatus.suspended_display_sleep":"suspended while displays sleep", "cameraStatus.suspended_low_brightness":"suspended at low brightness","cameraStatus.suspended_sensor_present":"Resting while the sensor detects someone","cameraStatus.checking":"waiting for first image", "cameraStatus.present":"face detected", "cameraStatus.absent":"no face detected", "cameraStatus.insufficient_light":"insufficient light", "popup.lowLight.title":"Low light", "popup.lowLight.text":"The camera cannot see enough to confirm presence. Protection waits for the light to return.", "statusItem.presence.detected":"TelaViva OLED: face detected", "statusItem.presence.absent":"TelaViva OLED: no face detected", "statusItem.presence.dark":"TelaViva OLED: insufficient light", "builtin.name":"MacBook screen", "builtin.protection.option.title":"Turn off the system's automatic brightness while this screen is protected", "builtin.protection.option.help":"Affects the macOS setting \"Automatically adjust brightness\", not this app's Automatic brightness tab. It is turned back on afterwards if it was on before.", "builtin.notice.autoBrightnessUnknown":"The system's automatic brightness could not be read, so it was left as is.", "builtin.notice.autoBrightnessNotChanged":"The system's automatic brightness could not be turned off. The screen is still dimmed, but macOS may brighten it again.", "builtin.notice.restoreFailed":"The screen brightness could not be restored yet. The app will keep trying.", "builtin.slider.disabledWhileProtected":"Locked while the screen is protected.", "builtin.protection.toggle.help":"Dim this screen when you step away or the screensaver starts.", "popup.protect":"Protect", "popup.footer.settings":"TelaViva Settings…", "popup.footer.quit":"Quit TelaViva", "protection.section.oled":"OLED protection", "protection.section.keepAwake":"Keep awake", "settings.permissions.title":"Permissions", "hardwareKeys.openSettings":"Open Settings", "hardwareKeys.stepHelp":"The step goes from 1 to 15 points per press.", "hardwareKeys.permissionsHelp":"macOS asks for both permissions the first time the routing is turned on.", "osd.title":"On-screen indicator", "osd.brightness.toggle":"Show when brightness changes", "osd.brightness.help":"Most monitors do not show brightness on their own screen.", "osd.volume.toggle":"Show when volume changes", "osd.volume.help":"Leave this off if the monitor already shows the volume on its own screen.", "osd.footer":"Appears on the adjusted monitor. The built-in screen keeps the system indicator.", "osd.label.brightness":"Brightness", "osd.label.volume":"Volume", "osd.announce.brightness":"Brightness of {0}: {1}%", "osd.announce.volume":"Volume of {0}: {1}%", "osd.announce.muted":"Volume of {0}: muted", "about.copyright":"© 2026 Cássio de Freitas e Silva", "about.update.lastChecked":"Last checked: {0}", "about.licenses.title":"Licenses","about.thirdParty.title":"Third-party components", "about.thirdParty.detail":"ONNX Runtime and RetinaFace model", "about.thirdParty.licenses":"Licenses…", "about.thirdParty.intro":"TelaViva OLED is distributed under the MIT license. The notices of the open-source components inside the app follow.", "about.thirdParty.hint":"Shows the license notices of the components.", "about.thirdParty.close":"Close", "about.thirdParty.missing":"The notices files are not in this build.", "about.thirdParty.loading":"Loading…", "about.project.title":"Project", "about.site.title":"Project site","about.site.open":"Open", "tray.menu.settings":"Settings", "tray.menu.about":"About TelaViva OLED", "tray.menu.quit":"Quit", "flyout.status.ambiguous":"Identical monitors cannot be told apart", "flyout.status.asleep":"Display asleep", "flyout.status.unsupported":"Controls not supported", "flyout.status.unavailable":"Not responding", "cameraPrivacyLink":"Open privacy settings", "about.versionLicense":"Version {0} · MIT License"],
        "pt-BR": ["app":"TelaViva OLED", "refresh":"Atualizar estado", "noDisplays":"Nenhum monitor controlável", "ddcUnavailable":"Controle externo indisponível até detectar uma conexão DDC compatível.", "coreUnavailable":"Serviço principal não conectado", "presenceUnavailable":"Detecção de presença indisponível","brightness":"Brilho", "volume":"Volume", "control.brightness.help":"Ajuste o brilho desta tela.", "control.volume.help":"Ajuste o volume dos alto-falantes deste monitor.", "control.protectionBrightness.help":"Escolha o brilho usado quando a proteção por presença ou pelo protetor de tela escurecer esta tela.", "unavailable":"indisponível", "controlFailed":"Não foi possível aplicar; exibindo valor confirmado", "general":"Geral", "language":"Idioma", "launch":"Abrir ao iniciar","launchHelp":"O TelaViva abre na barra de menus quando você entra no macOS.","presence":"Reduzir brilho quando não houver rosto", "presenceHelp":"A detecção facial só é ativada quando o detector local está disponível.", "presenceAnySource":"Escurecer quando ninguém for detectado", "presenceHelpAnySource":"Escurece as telas quando a fonte de presença não detecta ninguém.","presenceMinBrightness":"Verificar presença só acima do brilho", "presenceMinBrightness.forDisplay":"Salvo para a tela monitorada: {0}", "presenceMinBrightnessHelp":"A câmera fica desligada enquanto a tela monitorada estiver neste brilho ou abaixo. Cada tela lembra o seu próprio valor.", "monitored.title":"Tela monitorada", "monitored.automatic":"Automático (monitor externo principal, senão este Mac)", "monitored.help":"A tela cujo brilho decide se a câmera funciona. A escolha é lembrada por prioridade, como a câmera: se ela não estiver conectada, vale a próxima lembrada.","alwaysOnCamera":"Manter a câmera ligada", "alwaysOnCameraHelp":"Mantém a câmera ligada entre as verificações, respeitando as pausas por bateria e tela desligada. Com esta opção desligada, a câmera ainda fica ligada enquanto o app confirma que você saiu e aguarda seu retorno.", "alwaysOnCameraWarning":"Ligue esta opção se a câmera deixa de ver rostos ou indica \"pouca iluminação\" ao abrir a cada verificação. A câmera e a luz dela ficam ligadas e consomem mais energia.", "saver":"Reduzir durante o protetor de tela", "saverHelp":"Escurece as telas protegidas enquanto o protetor de tela estiver ativo.", "protectionBrightness":"Brilho na proteção", "protection.monitor.toggle":"Proteger este monitor", "protection.monitor.subtitle":"Monitor externo · DDC/CI","protection.monitors.title":"Monitores na proteção", "protection.monitors.none":"Nenhum monitor conectado", "protection.monitors.help":"Monitores desativados nunca são escurecidos pela proteção por presença ou protetor de tela. O suporte depende do monitor, cabo, dock, hub, adaptador e caminho de conexão.", "battery":"Suspender verificações na bateria", "batteryHelp":"Pausa a câmera enquanto o MacBook estiver fora da tomada.", "check":"Intervalo de verificação", "checkHelp":"Tempo entre verificações enquanto alguém está diante da tela.", "return":"Intervalo para retorno", "returnHelp":"Tempo entre verificações enquanto a tela está escurecida, para restaurar o brilho rápido.","camera":"Câmera", "cameraPicker":"Usar câmera padrão", "cameraHelp":"Só é solicitada quando houver um detector local validado e a proteção estiver ativa.", "hardwareKeys.title":"Controles pelo teclado", "hardwareKeys.toggle":"Direcionar teclas de brilho, volume e mudo a monitores externos", "hardwareKeys.help":"As teclas de brilho ajustam o monitor externo sob o ponteiro. As teclas de volume e de mudo só ajustam um monitor externo enquanto ele for a saída de som do Mac; caso contrário, o macOS controla o som, por exemplo com fones. O mudo zera o volume e o próximo toque o restaura. Requer acesso à Acessibilidade e ao Monitoramento de entrada. O passo é definido abaixo (1 a 15 pontos por toque); Shift+Option: 1 ponto.", "hardwareKeys.brightnessStep":"Passo da tecla de brilho", "hardwareKeys.volumeStep":"Passo da tecla de volume", "hardwareKeys.requestPermission":"Solicitar acesso à Acessibilidade","hardwareKeys.accessibility":"Acessibilidade", "hardwareKeys.inputMonitoring":"Monitoramento de entrada", "hardwareKeys.granted":"Concedido", "hardwareKeys.notGranted":"Não concedido", "hardwareKeys.requestInputMonitoring":"Solicitar acesso ao Monitoramento de entrada","hardwareKeys.status.inputMonitoringRequired":"É necessário permitir o Monitoramento de entrada para os controles pelo teclado. Conceda o acesso e volte a esta janela.", "hardwareKeys.status.disabled":"Direcionamento pelo teclado desativado", "hardwareKeys.status.enabled":"Direcionamento pelo teclado ativo", "hardwareKeys.status.permissionRequired":"É necessário permitir Acessibilidade. Conceda o acesso e tente novamente.", "hardwareKeys.status.permissionRevoked":"O acesso à Acessibilidade foi revogado. Conceda novamente e tente.", "hardwareKeys.status.listenerUnavailable":"O controle pelo teclado está indisponível; o macOS continua tratando as teclas.", "settings.tab.general":"Geral", "settings.tab.keyboard":"Teclado", "settings.tab.ambient":"Brilho automático","settings.tab.advanced":"Avançado","settings.tab.about":"Sobre", "settings.tab.protection":"Proteção", "protection.section.presence":"Verificação de presença", "popup.followsBuiltIn":"Segue a tela do MacBook","inference.title":"Dispositivo de inferência","inference.help":"O modo Automático usa CoreML validado e retorna à CPU em caso de falha.","inference.discreteHelp":"Neural Engine e GPU são preferências; o CoreML ainda pode executar algumas operações na CPU.","inference.auto":"Automático","inference.autoCoreML":"Automático (preferência CoreML)","inference.ane":"Neural Engine (preferência)","inference.gpu":"GPU (preferência)","inference.cpu":"CPU","inference.kind.integrated":"GPU integrada","inference.kind.discrete":"GPU dedicada","inference.missing":"Dispositivo indisponível","inference.missingWithId":"Dispositivo indisponível: {0}","inference.inUse":"Em uso: {0}","inference.notDecided":"O dispositivo é escolhido quando a detecção começa.","inference.notice.unavailable":"O dispositivo escolhido não está disponível. O modo Automático está sendo usado.","inference.notice.failed":"O dispositivo escolhido não conseguiu executar a detecção. A CPU está sendo usada.","about.update.title":"Atualizações","about.update.checking":"Verificando atualizações…","about.update.upToDate":"Você está na versão mais recente","about.update.available":"Atualização disponível: versão {version}","about.update.noRelease":"Nenhuma versão foi publicada ainda","about.update.rateLimited":"O GitHub está limitando as consultas. Tente novamente mais tarde.","about.update.failed":"Não foi possível verificar atualizações","about.update.checkNow":"Verificar atualizações","about.update.openRelease":"Abrir página da versão", "about.update.auto":"Verificar atualização automaticamente", "about.update.autoHelp":"Procura uma versão nova no máximo a cada 6 horas e avisa aqui. Nunca instala nada.", "ambient.unavailable.noBuiltInDisplay":"Este Mac não tem tela integrada.", "ambient.unavailable.brightnessNotAdjustable":"Este Mac não tem tela integrada com brilho ajustável.", "ambient.unavailable.apiUnavailable":"A interface de brilho do macOS não está disponível neste sistema.", "ambient.unavailable.displayOffline":"A tela integrada está desligada, em repouso ou espelhada, por exemplo com a tampa fechada. O recurso volta sozinho.", "ambient.unavailable.unknown":"Seguir o brilho do MacBook não está disponível agora.", "ambient.monitors.title":"Monitores externos", "ambient.monitors.none":"Nenhum monitor externo conectado", "ambient.status.eligible":"Calibrado", "ambient.status.uncalibrated":"Não calibrado", "ambient.status.unsupported":"Controle de brilho não suportado", "ambient.status.unstable":"Identidade do monitor instável", "calibration.points.title":"Pontos de calibração", "calibration.dialog.title":"Calibrar o monitor em %d%%", "calibration.help":"O monitor está neste brilho. Ajuste a tela do MacBook até as duas telas ficarem iguais e clique em Concluir para salvar o ponto.", "calibration.slider":"Brilho do MacBook", "calibration.waiting":"Aguardando o monitor atingir este brilho…", "calibration.cancel":"Cancelar", "calibration.done":"Concluir", "calibration.add.label":"Brilho do monitor para um novo ponto", "calibration.add.button":"Adicionar ponto", "calibration.recalibrate":"Calibrar", "calibration.remove":"Remover", "calibration.minPoints":"São necessários pelo menos dois pontos para concluir a calibração.", "calibration.point.row":"Monitor %d%% → MacBook %d%%", "calibration.notice.autoUnknown":"Não foi possível verificar o brilho automático; o brilho do MacBook pode variar durante a calibração.", "calibration.notice.autoNotChanged":"Não foi possível desativar o brilho automático; o brilho do MacBook pode variar durante a calibração.", "calibration.notice.builtInUnreadable":"Não foi possível ler o brilho do MacBook; a calibração não foi iniciada.", "calibration.notice.builtInWriteFailed":"Não foi possível alterar o brilho do MacBook; a calibração foi interrompida.", "calibration.notice.builtInUnavailable":"A calibração não pode ser feita com a tela do MacBook desligada ou fechada.", "calibration.notice.protectionActive":"A calibração não está disponível enquanto a tela interna está protegida. Ela pode ser feita quando a proteção terminar.", "calibration.notice.recoveryFailed":"A calibração anterior não pôde ser totalmente restaurada. Verifique o brilho do MacBook e o ajuste de brilho automático.", "systemLanguage":"Usar idioma do sistema", "english":"Inglês (EUA)", "portuguese":"Português (Brasil)", "loginItemFailureTitle":"Não foi possível alterar a inicialização", "loginItemFailure":"A configuração anterior foi restaurada. Detalhes:", "ok":"OK", "cameraStatus.ready":"funcionando", "cameraStatus.unavailable":"indisponível", "cameraStatus.busy":"sem imagem", "cameraStatus.permission":"permissão necessária", "cameraStatus.error":"erro", "cameraStatus.unknown":"desconhecido", "cameraStatus.disabled":"desativada", "cameraStatus.suspended":"suspensa", "cameraStatus.suspended_battery":"suspensa na bateria", "cameraStatus.suspended_power_unknown":"aguardando estado de energia", "cameraStatus.suspended_no_monitor":"sem monitor compatível", "cameraStatus.suspended_display_sleep":"suspensa enquanto os monitores dormem", "cameraStatus.suspended_low_brightness":"suspensa com brilho baixo","cameraStatus.suspended_sensor_present":"Em repouso enquanto o sensor detecta alguém","cameraStatus.checking":"aguardando primeira imagem", "cameraStatus.present":"rosto detectado", "cameraStatus.absent":"nenhum rosto detectado", "cameraStatus.insufficient_light":"pouca iluminação", "popup.lowLight.title":"Pouca iluminação", "popup.lowLight.text":"A câmera não enxerga o suficiente para confirmar presença. A proteção espera a luz voltar.", "statusItem.presence.detected":"TelaViva OLED: rosto detectado", "statusItem.presence.absent":"TelaViva OLED: nenhum rosto detectado", "statusItem.presence.dark":"TelaViva OLED: pouca iluminação", "builtin.name":"Tela do MacBook", "builtin.protection.option.title":"Desativar o brilho automático do sistema enquanto esta tela estiver protegida", "builtin.protection.option.help":"Afeta a configuração \"Ajustar brilho automaticamente\" do macOS, não a aba Brilho automático deste app. Ele é reativado depois, se estava ativado antes.", "builtin.notice.autoBrightnessUnknown":"Não foi possível ler o brilho automático do sistema; ele foi mantido como estava.", "builtin.notice.autoBrightnessNotChanged":"Não foi possível desativar o brilho automático do sistema. A tela continua escurecida, mas o macOS pode aumentar o brilho de novo.", "builtin.notice.restoreFailed":"Ainda não foi possível restaurar o brilho da tela. O app continuará tentando.", "builtin.slider.disabledWhileProtected":"Bloqueado enquanto a tela está protegida.", "builtin.protection.toggle.help":"Escurecer esta tela quando você se afastar ou o protetor de tela iniciar.", "popup.protect":"Proteger", "popup.footer.settings":"Ajustes do TelaViva…", "popup.footer.quit":"Encerrar o TelaViva", "protection.section.oled":"Proteção OLED", "protection.section.keepAwake":"Manter ativo", "settings.permissions.title":"Permissões", "hardwareKeys.openSettings":"Abrir Ajustes", "hardwareKeys.stepHelp":"O passo vai de 1 a 15 pontos por toque.", "hardwareKeys.permissionsHelp":"O macOS pede as duas permissões na primeira vez que o direcionamento é ligado.", "osd.title":"Indicador na tela", "osd.brightness.toggle":"Mostrar ao mudar o brilho", "osd.brightness.help":"A maioria dos monitores não mostra o brilho na própria tela.", "osd.volume.toggle":"Mostrar ao mudar o volume", "osd.volume.help":"Deixe desligado se o monitor já mostra o volume na própria tela.", "osd.footer":"Aparece no monitor ajustado. A tela integrada continua com o indicador do sistema.", "osd.label.brightness":"Brilho", "osd.label.volume":"Volume", "osd.announce.brightness":"Brilho do {0}: {1}%", "osd.announce.volume":"Volume do {0}: {1}%", "osd.announce.muted":"Volume do {0}: mudo", "about.copyright":"© 2026 Cássio de Freitas e Silva", "about.update.lastChecked":"Última verificação: {0}", "about.licenses.title":"Licenças","about.thirdParty.title":"Componentes de terceiros", "about.thirdParty.detail":"ONNX Runtime e modelo RetinaFace", "about.thirdParty.licenses":"Licenças…", "about.thirdParty.intro":"O TelaViva OLED é distribuído sob a licença MIT. Seguem os avisos dos componentes de código aberto dentro do aplicativo.", "about.thirdParty.hint":"Mostra os avisos de licença dos componentes.", "about.thirdParty.close":"Fechar", "about.thirdParty.missing":"Os arquivos de avisos não estão nesta versão.", "about.thirdParty.loading":"Carregando…", "about.project.title":"Projeto", "about.site.title":"Site do projeto","about.site.open":"Abrir", "tray.menu.settings":"Ajustes", "tray.menu.about":"Sobre o TelaViva OLED", "tray.menu.quit":"Encerrar o TelaViva", "flyout.status.ambiguous":"Monitores idênticos não podem ser distinguidos", "flyout.status.asleep":"Monitor em repouso", "flyout.status.unsupported":"Controles não suportados", "flyout.status.unavailable":"Sem resposta", "cameraPrivacyLink":"Abrir configurações de privacidade", "about.versionLicense":"Versão {0} · Licença MIT"]
    ]

    static let keepAwakeTranslations: [String: [String: String]] = [
        "en-US": [
            "keepAwake.toggle": "Keep awake while a face is detected",
            "keepAwake.toggleAnySource": "Keep awake while presence is detected",
            "keepAwake.helpAnySource": "Keeps the computer awake while presence is detected, on battery and at any brightness. macOS policies and manual lock or screensaver actions still take precedence.",
            "keepAwake.help": "Keeps monitoring active on battery and at any brightness. The camera and local face detection use power while this option is on. macOS policies and manual lock or screensaver actions still take precedence.",
            "keepAwake.monitoring": "Presence monitoring is active independently of OLED protection and the saved battery preference.",
            "keepAwake.requestPermission": "Allow activity events",
            "keepAwake.openPrivacy": "Open Privacy & Security",
            "keepAwake.status.disabled": "Keep awake is off",
            "keepAwake.status.awaiting": "Waiting for a fresh face detection",
            "keepAwake.status.awaitingSensor": "Waiting for the presence sensor",
            "keepAwake.status.awaitingBoth": "Waiting for a presence detection",
            "keepAwake.status.active": "Keep awake is in use. System policies may still take precedence.",
            "keepAwake.status.permission": "Permission is required to use Keep awake.",
            "keepAwake.status.unavailable": "Could not keep the computer awake.",
            "keepAwake.status.suspended": "Paused while the session or screen is unavailable.",
            "absence.section": "Absence",
            "absence.toggle": "Act after confirmed absence",
            "absence.action": "Action",
            "absence.action.lock": "Lock the screen",
            "absence.action.screensaver": "Show the screensaver",
            "absence.delay": "Wait before acting",
            "absence.help": "After the display dims because nobody is in front of the camera, the app waits this long and then locks the screen or starts the screensaver. Locking asks for your password when you return. The screensaver follows the system setting for asking for a password, and the brightness stays reduced under it until you are detected again. The app never unlocks the session. Locking relies on a macOS function that Apple may change. The wait is between 1 and 300 seconds.",
            "absence.helpAnySource": "After the display dims because nobody is detected, the app waits this long and then locks the screen or starts the screensaver. Locking asks for your password when you return. The screensaver follows the system setting for asking for a password, and the brightness stays reduced under it until you are detected again. The app never unlocks the session. Locking relies on a macOS function that Apple may change. The wait is between 1 and 300 seconds.",
            "faceConfidence.title": "Minimum face confidence",
            "faceConfidence.help": "How sure the detector must be before it counts a face. Raise it if the app sees someone when nobody is there. Lower it if the app misses you. Low values can take objects for a face and keep the screen lit.",
            "faceConfidence.useDefault": "Use default (50%)",
            "faceConfidence.reading": "Last check: {0}%",
            "faceConfidence.noReading": "Last check: no reading yet",
            "faceConfidence.readingHelp": "To test the room, step out of the camera's view where you can still read this. If a number stays here, choose a value above it."
        ],
        "pt-BR": [
            "keepAwake.toggle": "Manter ativo enquanto um rosto for detectado",
            "keepAwake.toggleAnySource": "Manter ativo enquanto houver presença detectada",
            "keepAwake.helpAnySource": "Mantém o computador ativo enquanto houver presença detectada, na bateria e com qualquer brilho. As políticas do macOS e ações manuais de bloqueio ou protetor de tela continuam prevalecendo.",
            "keepAwake.help": "Mantém o monitoramento ativo na bateria e em qualquer nível de brilho. A câmera e a detecção facial local consomem energia enquanto esta opção estiver ligada. As políticas do macOS e ações manuais de bloqueio ou protetor de tela continuam prevalecendo.",
            "keepAwake.monitoring": "O monitoramento de presença funciona independentemente da proteção OLED e do ajuste de bateria salvo.",
            "keepAwake.requestPermission": "Permitir eventos de atividade",
            "keepAwake.openPrivacy": "Abrir Privacidade e Segurança",
            "keepAwake.status.disabled": "Manter ativo está desligado",
            "keepAwake.status.awaiting": "Aguardando uma nova detecção de rosto",
            "keepAwake.status.awaitingSensor": "Aguardando o sensor de presença",
            "keepAwake.status.awaitingBoth": "Aguardando uma detecção de presença",
            "keepAwake.status.active": "Manter ativo está em uso. Políticas do sistema ainda podem prevalecer.",
            "keepAwake.status.permission": "É necessário permitir Acessibilidade para usar Manter ativo.",
            "keepAwake.status.unavailable": "Não foi possível manter o computador ativo.",
            "keepAwake.status.suspended": "Pausado enquanto a sessão ou a tela estiver indisponível.",
            "absence.section": "Ausência",
            "absence.toggle": "Agir após ausência confirmada",
            "absence.action": "Ação",
            "absence.action.lock": "Bloquear a tela",
            "absence.action.screensaver": "Mostrar a proteção de tela",
            "absence.delay": "Espera antes de agir",
            "absence.help": "Depois que a tela escurece porque ninguém está diante da câmera, o app espera esse tempo e então bloqueia a tela ou inicia a proteção de tela. O bloqueio pede sua senha quando você volta. A proteção de tela segue a configuração do sistema sobre pedir senha, e o brilho continua reduzido sob ela até você ser detectado de novo. O app nunca desbloqueia a sessão. O bloqueio usa uma função do macOS que a Apple pode mudar. A espera vai de 1 a 300 segundos.",
            "absence.helpAnySource": "Depois que a tela escurece porque ninguém é detectado, o app espera esse tempo e então bloqueia a tela ou inicia a proteção de tela. O bloqueio pede sua senha quando você volta. A proteção de tela segue a configuração do sistema sobre pedir senha, e o brilho continua reduzido sob ela até você ser detectado de novo. O app nunca desbloqueia a sessão. O bloqueio usa uma função do macOS que a Apple pode mudar. A espera vai de 1 a 300 segundos.",
            "faceConfidence.title": "Confiança mínima do rosto",
            "faceConfidence.help": "O quanto o detector precisa ter certeza para contar um rosto. Aumente se o app vê alguém quando não há ninguém. Diminua se o app não reconhece você. Valores baixos podem tomar objetos por um rosto e manter a tela acesa.",
            "faceConfidence.useDefault": "Usar padrão (50%)",
            "faceConfidence.reading": "Última verificação: {0}%",
            "faceConfidence.noReading": "Última verificação: ainda sem leitura",
            "faceConfidence.readingHelp": "Para testar o ambiente, saia da imagem da câmera, mas onde ainda consiga ler este número. Se um valor continuar aparecendo, escolha um acima dele."
        ]
    ]

    /// Texts of the Sensors page (MQTT sensors), and of the popup, status item and presence lines that a sensor changes.
    /// The Windows resource files hold the same keys with the same texts,
    /// and crates/telaviva-core/tests/ui_parity.rs checks them. The keys listed as macOS only are the exception.
    static let sensorTranslations: [String: [String: String]] = [
        "en-US": [
            "settings.tab.sensors": "Sensors",
            "sensors.server.title": "Server",
            "sensors.server.toggle": "Connect to an MQTT server",
            "sensors.address": "Address",
            "sensors.port": "Port",
            "sensors.user": "User name",
            "sensors.password.label": "Password",
            "sensors.password.saved": "Saved. Type to replace it.",
            "sensors.password.unreadable": "The saved password could not be read. Enter it again.",
            "sensors.password.saveFailed": "The password could not be saved.",
            "sensors.tls.toggle": "Encrypt the connection (TLS)",
            "sensors.tls.notice": "Without encryption, the password and sensor values cross your network in plain text.",
            "sensors.test.button": "Test connection",
            "sensors.test.testing": "Testing…",
            "sensors.test.success": "Connection works.",
            "sensors.server.remove": "Remove server",
            "sensors.state.off": "Off",
            "sensors.state.connecting": "Connecting…",
            "sensors.state.connected": "Connected",
            "sensors.state.disconnected": "Not connected",
            "sensors.error.unreachable": "The server did not answer. Check the address and port.",
            "sensors.error.localNetworkDenied": "Allow TelaViva OLED in System Settings, Privacy & Security, Local Network.",
            "sensors.error.hostNotFound": "This address was not found.",
            "sensors.error.tlsUntrusted": "The server's certificate is not trusted, expired or made for another name.",
            "sensors.error.tlsFailed": "The encrypted connection failed. Check that the port accepts TLS.",
            "sensors.error.auth": "The server refused the user name or password.",
            "sensors.error.rejected": "The server refused the connection.",
            "sensors.error.subscribeDenied": "The server does not allow reading some topics.",
            "sensors.error.protocol": "The server sent an invalid answer.",
            "sensors.error.closed": "The connection was closed.",
            "sensors.invalid.address": "Enter an address without spaces, “/” or “@”.",
            "sensors.invalid.port": "The port is a number from 1 to 65535.",
            "sensors.needAddress": "Enter the server address first.",
            "sensors.list.title": "Sensors",
            "sensors.empty": "No sensors yet.",
            "sensors.add.open": "Add sensor…",
            "sensors.rename": "Rename",
            "sensors.renameButton": "Rename…",
            "sensors.remove.button": "Remove",
            "sensors.cancel": "Cancel",
            "sensors.kind.number": "Number",
            "sensors.kind.boolean": "Yes or no",
            "sensors.value.present": "Present",
            "sensors.value.absent": "Absent",
            "sensors.value.waiting": "Waiting for a value",
            "sensors.value.offline": "Offline",
            "sensors.value.invalid": "Unreadable value",
            "sensors.received.none": "Not received yet",
            "sensors.received.seconds": "Received {0} s ago",
            "sensors.received.minutes": "Received {0} min ago",
            "sensors.remove.confirm.title": "Remove “{0}”?",
            "sensors.remove.confirm.brightness": "These monitors lose their brightness settings for it: {0}.",
            "sensors.remove.confirm.presence": "Presence detection from the sensor stops.",
            "sensors.add.title": "Add sensor",
            "sensors.add.confirm": "Add",
            "sensors.add.search": "Search topics",
            "sensors.add.topics": "Topics",
            "sensors.add.typeTopic": "Type a topic",
            "sensors.add.topic": "Topic",
            "sensors.add.field": "Field (JSON Pointer)",
            "sensors.add.type": "Type",
            "sensors.add.name": "Name",
            "sensors.add.present": "Value that means present",
            "sensors.add.absent": "Value that means absent",
            "sensors.add.availability": "Online/offline topic (optional)",
            "sensors.add.current": "Current value: {0}",
            "sensors.add.truncated": "Only part of the list is shown. Type the topic to add one that is missing.",
            "sensors.add.listing": "Listing topics…",
            "sensors.add.refused": "The server does not allow listing topics. Type the topic instead.",
            "flyout.followsSensor": "Follows a sensor",
            "flyout.sensorHeld": "Manual level until the light changes",
            "flyout.sensorWaiting": "Waiting for the sensor",
            "flyout.sensorFallbackLaptop": "Sensor unavailable, following the MacBook screen",
            "flyout.sensorFallbackManual": "Sensor unavailable, manual control",
            "flyout.presence.detected": "Presence: detected",
            "flyout.presence.absent": "Presence: nobody",
            "flyout.presence.waiting": "Presence: confirming absence",
            "flyout.presence.off": "Presence: off",
            "flyout.presence.unknown": "Presence: unknown",
            "flyout.presence.noSensor": "No presence sensor chosen",
            "flyout.presence.serverDisconnected": "Sensor server disconnected",
            "flyout.presence.sensorOffline": "Presence sensor offline",
            "flyout.presence.sensorWaiting": "Waiting for the presence sensor",
            "flyout.presence.sensorInvalid": "Presence sensor value not recognized",
            "statusItem.presence.sensorDetected": "TelaViva OLED: presence detected",
            "statusItem.presence.sensorAbsent": "TelaViva OLED: no presence detected",
            "ambient.source.title": "Brightness source",
            "ambient.source.help": "Choose what sets the brightness of the external monitors: off, the MacBook screen, or a light sensor.",
            "ambient.source.off": "Off",
            "ambient.source.laptop": "MacBook screen",
            "ambient.source.sensor": "Sensor",
            "ambient.sensor.noSensor": "No number sensor is set up yet. Add one on the Sensors page to match the monitors to its light.",
            "ambient.sensor.picker": "Light sensor",
            "ambient.sensor.points": "Sensor points",
            "ambient.sensor.point": "{0} → {1}%",
            "ambient.sensor.useLight": "Use the current light…",
            "ambient.sensor.addValue": "Add a value…",
            "ambient.sensor.edit": "Edit…",
            "ambient.sensorStatus.notConfigured": "Choose a sensor and add at least two points",
            "ambient.sensorStatus.following": "Following the sensor",
            "ambient.sensorStatus.calibrating": "Paused while you set a point",
            "presenceSource.title": "Presence source",
            "presenceSource.help": "Camera uses the webcam. Sensor uses a yes-or-no MQTT sensor. Camera and sensor reports presence when either one detects it.",
            "presenceSource.camera": "Camera",
            "presenceSource.sensor": "Sensor",
            "presenceSource.both": "Camera and sensor",
            "presenceSensor.title": "Presence sensor",
            "presenceSensor.help": "The yes-or-no sensor that reports whether someone is in front of the screen.",
            "presenceSensor.noSensor": "No yes-or-no sensor is set up yet. Add one on the Sensors page.",
            "presenceSensor.wait": "Absence wait",
            "presenceSensor.waitHelp": "Seconds the sensor must report absence before it counts. From 0 to 600.",
            "presenceSensor.cameraOnly": "Only used with the camera",
            "sensorPoint.currentTitle": "Set the point at the current light",
            "sensorPoint.currentHelp": "The point uses the sensor's current value. Move the slider until the monitor looks right for this light, then select Save.",
            "sensorPoint.typeTitle": "Add a value",
            "sensorPoint.editTitle": "Edit a value",
            "sensorPoint.typeHelp": "Type the sensor value and the brightness it should set, then select Save.",
            "sensorPoint.save": "Save",
            "sensorPoint.brightness": "Monitor brightness",
            "sensorPoint.value": "Sensor value",
            "sensorPoint.valueNow": "The sensor reads {0}",
            "sensorPoint.noValue": "The sensor has no value yet.",
            "sensorPoint.full": "This sensor already has 32 points for this monitor. Remove one to add another.",
            "sensors.none": "None",
            "sensors.openPage": "Open the Sensors page"
        ],
        "pt-BR": [
            "settings.tab.sensors": "Sensores",
            "sensors.server.title": "Servidor",
            "sensors.server.toggle": "Conectar a um servidor MQTT",
            "sensors.address": "Endereço",
            "sensors.port": "Porta",
            "sensors.user": "Usuário",
            "sensors.password.label": "Senha",
            "sensors.password.saved": "Salva. Digite para substituir.",
            "sensors.password.unreadable": "Não foi possível ler a senha salva. Digite-a novamente.",
            "sensors.password.saveFailed": "Não foi possível salvar a senha.",
            "sensors.tls.toggle": "Criptografar a conexão (TLS)",
            "sensors.tls.notice": "Sem criptografia, a senha e os valores dos sensores passam pela sua rede sem proteção.",
            "sensors.test.button": "Testar conexão",
            "sensors.test.testing": "Testando…",
            "sensors.test.success": "A conexão funciona.",
            "sensors.server.remove": "Remover servidor",
            "sensors.state.off": "Desligado",
            "sensors.state.connecting": "Conectando…",
            "sensors.state.connected": "Conectado",
            "sensors.state.disconnected": "Desconectado",
            "sensors.error.unreachable": "O servidor não respondeu. Confira o endereço e a porta.",
            "sensors.error.localNetworkDenied": "Permita o TelaViva OLED em Ajustes do Sistema, Privacidade e Segurança, Rede Local.",
            "sensors.error.hostNotFound": "Este endereço não foi encontrado.",
            "sensors.error.tlsUntrusted": "O certificado do servidor não é confiável, expirou ou é de outro nome.",
            "sensors.error.tlsFailed": "A conexão criptografada falhou. Confira se a porta aceita TLS.",
            "sensors.error.auth": "O servidor recusou o usuário ou a senha.",
            "sensors.error.rejected": "O servidor recusou a conexão.",
            "sensors.error.subscribeDenied": "O servidor não permite ler alguns tópicos.",
            "sensors.error.protocol": "O servidor enviou uma resposta inválida.",
            "sensors.error.closed": "A conexão foi encerrada.",
            "sensors.invalid.address": "Digite um endereço sem espaços, “/” ou “@”.",
            "sensors.invalid.port": "A porta é um número de 1 a 65535.",
            "sensors.needAddress": "Informe primeiro o endereço do servidor.",
            "sensors.list.title": "Sensores",
            "sensors.empty": "Nenhum sensor ainda.",
            "sensors.add.open": "Adicionar sensor…",
            "sensors.rename": "Renomear",
            "sensors.renameButton": "Renomear…",
            "sensors.remove.button": "Remover",
            "sensors.cancel": "Cancelar",
            "sensors.kind.number": "Número",
            "sensors.kind.boolean": "Sim ou não",
            "sensors.value.present": "Presente",
            "sensors.value.absent": "Ausente",
            "sensors.value.waiting": "Aguardando um valor",
            "sensors.value.offline": "Offline",
            "sensors.value.invalid": "Valor ilegível",
            "sensors.received.none": "Ainda não recebido",
            "sensors.received.seconds": "Recebido há {0} s",
            "sensors.received.minutes": "Recebido há {0} min",
            "sensors.remove.confirm.title": "Remover “{0}”?",
            "sensors.remove.confirm.brightness": "Estes monitores perdem as configurações de brilho deste sensor: {0}.",
            "sensors.remove.confirm.presence": "A detecção de presença pelo sensor para.",
            "sensors.add.title": "Adicionar sensor",
            "sensors.add.confirm": "Adicionar",
            "sensors.add.search": "Buscar tópicos",
            "sensors.add.topics": "Tópicos",
            "sensors.add.typeTopic": "Digitar um tópico",
            "sensors.add.topic": "Tópico",
            "sensors.add.field": "Campo (JSON Pointer)",
            "sensors.add.type": "Tipo",
            "sensors.add.name": "Nome",
            "sensors.add.present": "Valor que significa presente",
            "sensors.add.absent": "Valor que significa ausente",
            "sensors.add.availability": "Tópico de online/offline (opcional)",
            "sensors.add.current": "Valor atual: {0}",
            "sensors.add.truncated": "Só parte da lista é exibida. Digite o tópico para adicionar um que falte.",
            "sensors.add.listing": "Listando tópicos…",
            "sensors.add.refused": "O servidor não permite listar tópicos. Digite o tópico.",
            "flyout.followsSensor": "Segue um sensor",
            "flyout.sensorHeld": "Nível manual até a luz mudar",
            "flyout.sensorWaiting": "Aguardando o sensor",
            "flyout.sensorFallbackLaptop": "Sensor indisponível, seguindo a tela do MacBook",
            "flyout.sensorFallbackManual": "Sensor indisponível, controle manual",
            "flyout.presence.detected": "Presença: detectada",
            "flyout.presence.absent": "Presença: ninguém",
            "flyout.presence.waiting": "Presença: confirmando ausência",
            "flyout.presence.off": "Presença: desligada",
            "flyout.presence.unknown": "Presença: desconhecida",
            "flyout.presence.noSensor": "Nenhum sensor de presença escolhido",
            "flyout.presence.serverDisconnected": "Servidor de sensores desconectado",
            "flyout.presence.sensorOffline": "Sensor de presença offline",
            "flyout.presence.sensorWaiting": "Aguardando o sensor de presença",
            "flyout.presence.sensorInvalid": "Valor do sensor de presença não reconhecido",
            "statusItem.presence.sensorDetected": "TelaViva OLED: presença detectada",
            "statusItem.presence.sensorAbsent": "TelaViva OLED: nenhuma presença detectada",
            "ambient.source.title": "Fonte do brilho",
            "ambient.source.help": "Escolha o que define o brilho dos monitores externos: desligado, a tela do MacBook ou um sensor de luz.",
            "ambient.source.off": "Desligado",
            "ambient.source.laptop": "Tela do MacBook",
            "ambient.source.sensor": "Sensor",
            "ambient.sensor.noSensor": "Nenhum sensor de número configurado ainda. Adicione um na página Sensores para ajustar os monitores à luz dele.",
            "ambient.sensor.picker": "Sensor de luz",
            "ambient.sensor.points": "Pontos do sensor",
            "ambient.sensor.point": "{0} → {1}%",
            "ambient.sensor.useLight": "Usar a luz atual…",
            "ambient.sensor.addValue": "Adicionar um valor…",
            "ambient.sensor.edit": "Editar…",
            "ambient.sensorStatus.notConfigured": "Escolha um sensor e adicione pelo menos dois pontos",
            "ambient.sensorStatus.following": "Seguindo o sensor",
            "ambient.sensorStatus.calibrating": "Pausado enquanto você define um ponto",
            "presenceSource.title": "Fonte de presença",
            "presenceSource.help": "Câmera usa a webcam. Sensor usa um sensor MQTT de sim ou não. Câmera e sensor informa presença quando qualquer um dos dois a detecta.",
            "presenceSource.camera": "Câmera",
            "presenceSource.sensor": "Sensor",
            "presenceSource.both": "Câmera e sensor",
            "presenceSensor.title": "Sensor de presença",
            "presenceSensor.help": "O sensor de sim ou não que informa se alguém está em frente à tela.",
            "presenceSensor.noSensor": "Nenhum sensor de sim ou não configurado ainda. Adicione um na página Sensores.",
            "presenceSensor.wait": "Espera de ausência",
            "presenceSensor.waitHelp": "Segundos que o sensor deve informar ausência até ela valer. De 0 a 600.",
            "presenceSensor.cameraOnly": "Usado apenas com a câmera",
            "sensorPoint.currentTitle": "Definir o ponto na luz atual",
            "sensorPoint.currentHelp": "O ponto usa o valor atual do sensor. Ajuste o controle até o monitor ficar bem para esta luz e escolha Salvar.",
            "sensorPoint.typeTitle": "Adicionar um valor",
            "sensorPoint.editTitle": "Editar um valor",
            "sensorPoint.typeHelp": "Digite o valor do sensor e o brilho que ele deve definir, depois escolha Salvar.",
            "sensorPoint.save": "Salvar",
            "sensorPoint.brightness": "Brilho do monitor",
            "sensorPoint.value": "Valor do sensor",
            "sensorPoint.valueNow": "O sensor lê {0}",
            "sensorPoint.noValue": "O sensor ainda não tem valor.",
            "sensorPoint.full": "Este sensor já tem 32 pontos neste monitor. Remova um para adicionar outro.",
            "sensors.none": "Nenhum",
            "sensors.openPage": "Abrir a página Sensores"
        ]
    ]

    /// The language the strings and dates use: pt-BR for an explicit Portuguese setting or, under "auto", a Portuguese
    /// system language; en-US otherwise.
    static func resolvedLanguage(_ locale: String?) -> String {
        locale == "pt-BR" || (locale == "auto" && Locale.preferredLanguages.first?.hasPrefix("pt") == true) ? "pt-BR" : "en-US"
    }

    static func string(_ key: String, locale: String?) -> String {
        let selected = resolvedLanguage(locale)
        return translations[selected]?[key] ?? keepAwakeTranslations[selected]?[key] ?? sensorTranslations[selected]?[key] ?? key
    }

    static func inferenceActiveLabel(id: String, fallback: String, locale: String?) -> String {
        let key: String
        switch id {
        case "auto": key = "inference.autoCoreML"
        case "ane": key = "inference.ane"
        case "gpu": key = "inference.gpu"
        case "cpu": key = "inference.cpu"
        default: return fallback
        }
        return string(key, locale: locale)
    }

    static func inferenceUnavailableLabel(id: String, locale: String?) -> String {
        string("inference.missingWithId", locale: locale).replacingOccurrences(of: "{0}", with: id)
    }

    static func cameraStatus(_ snapshot: CoreSnapshot, locale: String?) -> String {
        guard let camera = snapshot.camera else {
            return string("cameraStatus.unavailable", locale: locale)
        }
        let status = camera.display_status ?? camera.status ?? "unknown"
        return string("cameraStatus.\(status)", locale: locale)
    }

    static func cameraInlineStatus(status: String, locale: String?) -> String {
        "\(string("camera", locale: locale)): \(string("cameraStatus.\(status)", locale: locale))"
    }

    static func cameraInlineStatus(_ snapshot: CoreSnapshot, locale: String?) -> String {
        let status = snapshot.camera?.display_status ?? snapshot.camera?.status ?? "unavailable"
        return cameraInlineStatus(status: status, locale: locale)
    }

    /// Whether the camera currently reports a face. The status dot is cyan only while this is true; the text beside it
    /// still shows the full camera state, so the dot never claims more than the text does.
    static func cameraReportsFace(_ snapshot: CoreSnapshot) -> Bool {
        snapshot.camera?.presence == "present"
    }

    /// Whether the camera cannot see enough to decide presence (the core reports `insufficient_light`).
    /// The popup shows its low-light banner while this is true. A sensor source has no camera light, so it never is.
    static func cameraInLowLight(_ snapshot: CoreSnapshot) -> Bool {
        snapshot.presence.source != .sensor && snapshot.camera?.presence == "insufficient_light"
    }

    /// The popup header dot: orange (warning) for the attention of a sensor problem or for low light, cyan (ok) while
    /// presence is detected, neutral otherwise. The camera source reads a face; a sensor source reads the presence state.
    /// Settings > Advanced keeps its own neutral dot on purpose.
    static func cameraStatusKind(_ snapshot: CoreSnapshot) -> StatusKind {
        if snapshot.presence.source != .camera && snapshot.presence.needsAttention { return .warning }
        if cameraInLowLight(snapshot) { return .warning }
        if snapshot.presence.source != .camera { return snapshot.presence.detected ? .ok : .neutral }
        return cameraReportsFace(snapshot) ? .ok : .neutral
    }

    /// The popup header line when a sensor decides presence: the presence text in place of the camera line.
    static func presenceStatus(_ snapshot: CoreSnapshot, locale: String?) -> String {
        string(snapshot.presence.stateKey, locale: locale)
    }

    /// The problem text under the camera line when the camera and a sensor decide presence together; nil when there is
    /// nothing to show.
    static func presenceProblem(_ snapshot: CoreSnapshot, locale: String?) -> String? {
        guard snapshot.presence.source == .cameraAndSensor, let key = snapshot.presence.problemKey else { return nil }
        return string(key, locale: locale)
    }
}
