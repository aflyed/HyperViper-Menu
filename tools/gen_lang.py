#!/usr/bin/env python3
"""Builds src/lang_table.inc (German and Spanish) from the runtime strings.

The keys are dumped with tools/lang_dump.cpp; the remaining UI strings are taken from tr("...")
calls in the sources plus MANUAL_EXTRA below. Hand-written overrides cover the menu, the
categories, the new mods and terms a machine translator gets wrong. The rest comes from the
Google Translate web endpoint and is cached in /tmp/hv_lang_cache.json so reruns are cheap.

Usage (from quest-mod/):
    python3 tools/gen_lang.py /tmp/lang_strings.jsonl
"""
import json
import os
import re
import sys
import time
import urllib.parse
import urllib.request

OUT = os.path.join(os.path.dirname(__file__), "..", "src", "lang_table.inc")
CACHE = "/tmp/hv_lang_cache.json"
SRC_FILES = ["src/mod.cpp", "src/imgui_menu.cpp", "src/mods.cpp", "src/sound.cpp", "src/soundboard.cpp", "src/stream.cpp", "src/about.cpp"]

# Keys that must stay native in the language picker, and keys with nothing to translate.
SKIP = {"English", "Deutsch", "Español"}

# Manual translations: English -> (Deutsch, Español).
OVERRIDES = {
    # Categories
    "Fly": ("Fliegen", "Volar"),
    "Speed": ("Tempo", "Velocidad"),
    "Rig": ("Rig", "Rig"),
    "Gravity": ("Schwerkraft", "Gravedad"),
    "Platforms": ("Plattformen", "Plataformas"),
    "Teleport": ("Teleport", "Teletransporte"),
    "Tag": ("Tag", "Tag"),
    "Build": ("Bauen", "Construir"),
    "Effects": ("Effekte", "Efectos"),
    "World": ("Welt", "Mundo"),
    "Movement": ("Bewegung", "Movimiento"),
    "Sound": ("Sound", "Sonido"),
    "Microphone": ("Mikrofon", "Micrófono"),
    "Info Display": ("Info-Anzeige", "Info en pantalla"),
    "Performance": ("Leistung", "Rendimiento"),
    "Menu Settings": ("Menü-Einstellungen", "Ajustes del menú"),
    # Menu
    "HyperViper Menu": ("HyperViper-Menü", "Menú HyperViper"),
    "Enabled": ("Aktiviert", "Activado"),
    "Disconnect": ("Trennen", "Desconectar"),
    "Return": ("Zurück", "Volver"),
    "< Back": ("< Zurück", "< Atrás"),
    "Search": ("Suche", "Buscar"),
    "No results found": ("Keine Ergebnisse", "Sin resultados"),
    "Nothing is on yet": ("Noch nichts an", "Nada activado aún"),
    "Del": ("Löschen", "Borrar"),
    "Enter": ("Enter", "Enter"),
    "Clear": ("Leeren", "Limpiar"),
    "Close": ("Schließen", "Cerrar"),
    "Space": ("Leertaste", "Espacio"),
    "What it does": ("Was er macht", "Qué hace"),
    "How to use it": ("So benutzt du ihn", "Cómo se usa"),
    "Go": ("Los", "Ir"),
    "(not in this version)": ("(nicht in dieser Version)", "(no está en esta versión)"),
    "Not in this version of the game": ("Nicht in dieser Spielversion", "No está en esta versión del juego"),
    "Locked in this lobby": ("In dieser Lobby gesperrt", "Bloqueado en esta sala"),
    "Page %s of %s": ("Seite %s von %s", "Página %s de %s"),
    "Hold %s and press a mod to read about it": (
        "%s halten und einen Mod drücken, um ihn zu lesen",
        "Mantén %s y pulsa un mod para leerlo",
    ),
    "The side buttons show the next mod": (
        "Die Seitentasten zeigen den nächsten Mod",
        "Los botones laterales muestran el siguiente mod",
    ),
    "Hold %s: info": ("%s halten: Info", "Mantén %s: info"),
    # Illegal Mode and the ban warning
    "Illegal Mode": ("Illegaler Modus", "Modo ilegal"),
    "Illegal: ON": ("Illegal: AN", "Ilegal: ACTIVADO"),
    "Confirm Illegal": ("Illegal bestätigen", "Confirmar ilegal"),
    "Enable anyway": ("Trotzdem aktivieren", "Activar de todos modos"),
    "Ban warning": ("Bann-Warnung", "Advertencia de baneo"),
    "Ban risk: press Illegal again to confirm": (
        "Bann-Gefahr: Illegal erneut drücken",
        "Riesgo de baneo: pulsa Illegal otra vez",
    ),
    "Ban warning: press %s": ("Bann-Warnung: %s drücken", "Advertencia de baneo: pulsa %s"),
    "ILLEGAL MODE: ON - BAN RISK": (
        "ILLEGALER MODUS: AN - BANN-GEFAHR",
        "MODO ILEGAL: ACTIVADO - RIESGO DE BANEO",
    ),
    "Illegal Mode lets mods run in public lobbies. That is cheating and Gorilla Tag can ban your account.": (
        "Der illegale Modus erlaubt Mods in öffentlichen Lobbys. Das ist Cheating und Gorilla Tag kann dein Konto sperren.",
        "El modo ilegal permite usar mods en salas públicas. Eso es hacer trampa y Gorilla Tag puede banear tu cuenta.",
    ),
    "Press Confirm Illegal (or Enable anyway) to accept the risk. Press Return or Back to cancel.": (
        "Drücke Illegal bestätigen (oder Trotzdem aktivieren), um das Risiko zu akzeptieren. Drücke Zurück zum Abbrechen.",
        "Pulsa Confirmar ilegal (o Activar de todos modos) para aceptar el riesgo. Pulsa Volver para cancelar.",
    ),
    "How to continue": ("So geht es weiter", "Cómo continuar"),
    # Lobby status
    "Not in a lobby": ("Nicht in einer Lobby", "No estás en una sala"),
    "LOCKED: public lobby": ("GESPERRT: öffentliche Lobby", "BLOQUEADO: sala pública"),
    "Private lobby": ("Private Lobby", "Sala privada"),
    "Modded lobby": ("Modded Lobby", "Sala con mods"),
    "LOCKED: can't check lobby": ("GESPERRT: Lobby nicht prüfbar", "BLOQUEADO: no se puede comprobar la sala"),
    # Microphone indicator and compass
    "MIC ON": ("MIKRO AN", "MIC ON"),
    "MIC OFF": ("MIKRO AUS", "MIC OFF"),
    "N": ("N", "N"),
    "NE": ("NO", "NE"),
    "E": ("O", "E"),
    "SE": ("SO", "SE"),
    "S": ("S", "S"),
    "SW": ("SW", "SO"),
    "W": ("W", "O"),
    "NW": ("NW", "NO"),
    # HUD overlays
    "Height %.1f m": ("Höhe %.1f m", "Altura %.1f m"),
    "Travelled %.0f m": ("Gelaufen %.0f m", "Recorrido %.0f m"),
    "Facing %s": ("Blick: %s", "Mirando %s"),
    "Angle %.0f, %.0f": ("Winkel %.0f, %.0f", "Ángulo %.0f, %.0f"),
    "Played %d:%02d:%02d": ("Gespielt %d:%02d:%02d", "Jugado %d:%02d:%02d"),
    "Frame %ld": ("Frame %ld", "Fotograma %ld"),
    "Average %.0f FPS": ("Durchschnitt %.0f FPS", "Promedio %.0f FPS"),
    "Memory %ld MB": ("Speicher %ld MB", "Memoria %ld MB"),
    # Speed, boost and Tag mods
    "Fly Speed": ("Flugtempo", "Velocidad de vuelo"),
    "Speed Boost": ("Speed-Boost", "Aumento de velocidad"),
    "You jump faster and further when you push off.": (
        "Du springst schneller und weiter, wenn du dich abstößt.",
        "Saltas más rápido y más lejos cuando te impulsas.",
    ),
    "Switch it on and play normally. Boost Strength sets how much.": (
        "Schalte es ein und spiele normal. Boost-Stärke bestimmt, wie stark.",
        "Actívalo y juega normal. La fuerza del impulso decide cuánto.",
    ),
    "Grip Speed Boost": ("Grip-Speed-Boost", "Impulso con agarre"),
    "Grip Speed Boost [RG]": ("Grip-Speed-Boost [RG]", "Impulso con agarre [RG]"),
    "Speed Boost only when you want it.": (
        "Speed-Boost nur, wenn du ihn willst.",
        "Aumento de velocidad solo cuando quieras.",
    ),
    "Hold right grip while you push off. Boost Strength sets how much.": (
        "Halte den rechten Griff, während du dich abstößt. Boost-Stärke bestimmt, wie stark.",
        "Mantén el agarre derecho mientras te impulsas. La fuerza del impulso decide cuánto.",
    ),
    "Boost Strength": ("Boost-Stärke", "Fuerza del impulso"),
    "How strong Speed Boost, Grip Speed Boost and Speed Boost Gun are.": (
        "Wie stark Speed-Boost, Grip-Speed-Boost und die Speed-Boost-Pistole sind.",
        "Cuánto empujan el aumento de velocidad, el de agarre y la pistola de impulso.",
    ),
    "Press it for the next one: Light, Normal, Strong, Insane.": (
        "Drücke sie für die nächste Stufe: Leicht, Normal, Stark, Wahnsinnig.",
        "Púlsalo para la siguiente: Ligero, Normal, Fuerte, Demencial.",
    ),
    "Speed Boost Gun": ("Speed-Boost-Pistole", "Pistola de impulso"),
    "Speed Boost Gun [RG + RT]": ("Speed-Boost-Pistole [RG + RT]", "Pistola de impulso [RG + RT]"),
    "Shoots a speed burst that launches you where your hand points.": (
        "Schießt einen Temposchub, der dich in die Richtung deiner Hand katapultiert.",
        "Dispara un impulso de velocidad que te lanza hacia donde apunta tu mano.",
    ),
    "Hold right grip to aim, then pull right trigger. Boost Strength sets how strong it is.": (
        "Halte den rechten Griff zum Zielen, dann drücke den rechten Trigger. Boost-Stärke bestimmt die Stärke.",
        "Mantén el agarre derecho para apuntar y pulsa el gatillo derecho. La fuerza del impulso decide cuánto empuja.",
    ),
    "Momentum Boost [A]": ("Schwung-Boost [A]", "Impulso de momento [A]"),
    "Adds half of your current speed again, up to 35 m/s.": (
        "Gibt die Hälfte deiner aktuellen Geschwindigkeit dazu, bis 35 m/s.",
        "Suma otra vez la mitad de tu velocidad actual, hasta 35 m/s.",
    ),
    "Press A while you are moving.": ("Drücke A, während du dich bewegst.", "Pulsa A mientras te mueves."),
    "Uncap Max Velocity": ("Max. Tempo aufheben", "Quitar límite de velocidad"),
    "Removes the game's top speed, so harder pushes make you faster.": (
        "Hebt das Tempolimit des Spiels auf, damit härtere Stöße dich schneller machen.",
        "Quita el límite de velocidad del juego: los impulsos más fuertes te hacen más rápido.",
    ),
    "Switch it on and swing your arms harder.": (
        "Schalte es ein und schwinge deine Arme stärker.",
        "Actívalo y mueve los brazos con más fuerza.",
    ),
    "Always Max Velocity": ("Immer max. Tempo", "Siempre velocidad máxima"),
    "Every push sends you off at the top speed, even a small one.": (
        "Jeder Stoß schickt dich mit Höchsttempo los, auch ein kleiner.",
        "Cada impulso te lanza a la velocidad máxima, incluso uno pequeño.",
    ),
    "Switch it on and push off anything.": (
        "Schalte es ein und stoße dich von irgendetwas ab.",
        "Actívalo e impulsate desde cualquier cosa.",
    ),
    "PBBV Walk": ("PBBV-Laufen", "Caminar PBBV"),
    "Pushing off doesn't launch you any more, so you walk instead of jump.": (
        "Abstoßen katapultiert dich nicht mehr, du läufst statt zu springen.",
        "Impulsarte ya no te lanza, así que caminas en vez de saltar.",
    ),
    "Switch it on and walk with your hands on the ground.": (
        "Schalte es ein und laufe mit den Händen auf dem Boden.",
        "Actívalo y camina con las manos en el suelo.",
    ),
    "Tag Gun [RG + RT]": ("Tag-Pistole [RG + RT]", "Pistola Tag [RG + RT]"),
    "Tags the monkey nearest your aim from up to 6 m.": (
        "Taggt den Affen, der deinem Ziel am nächsten ist, bis 6 m.",
        "Hace tag al mono más cercano a tu puntería, hasta 6 m.",
    ),
    "Tags the monkey nearest your aim, up to 6 m (24 m as host), in public lobbies too.": (
        "Taggt den Affen, der deinem Ziel am nächsten ist, bis 6 m (24 m als Host), auch in öffentlichen Lobbys.",
        "Hace tag al mono más cercano a tu puntería, hasta 6 m (24 m como anfitrión), también en salas públicas.",
    ),
    "You must be It, or host (master client). Hold right grip to aim, then pull right trigger.": (
        "Du musst It oder Host (Master Client) sein. Halte den rechten Griff zum Zielen, dann drücke den rechten Trigger.",
        "Debes ser It o anfitrión (master client). Mantén el agarre derecho para apuntar y pulsa el gatillo derecho.",
    ),
    "You must be It first. Hold right grip to aim, then pull right trigger.": (
        "Du musst zuerst It sein. Halte den rechten Griff zum Zielen, dann drücke den rechten Trigger.",
        "Primero debes ser It. Mantén el agarre derecho para apuntar y pulsa el gatillo derecho.",
    ),
    "Tag Blast [RT]": ("Tag-Blitz [RT]", "Ráfaga Tag [RT]"),
    "Tags every monkey within 6 m at once.": (
        "Taggt alle Affen innerhalb von 6 m auf einmal.",
        "Hace tag a todos los monos a menos de 6 m a la vez.",
    ),
    "Tags every monkey near you at once, up to 6 m (24 m as host), also in public lobbies.": (
        "Taggt alle Affen in deiner Nähe auf einmal, bis 6 m (24 m als Host), auch in öffentlichen Lobbys.",
        "Hace tag a todos los monos cercanos a la vez, hasta 6 m (24 m como anfitrión), también en salas públicas.",
    ),
    "You must be It, or host (master client). Pull right trigger.": (
        "Du musst It oder Host (Master Client) sein. Drücke den rechten Trigger.",
        "Debes ser It o anfitrión (master client). Pulsa el gatillo derecho.",
    ),
    "You must be It first. Pull right trigger.": (
        "Du musst zuerst It sein. Drücke den rechten Trigger.",
        "Primero debes ser It. Pulsa el gatillo derecho.",
    ),
    "Auto Tag [Near]": ("Auto-Tag [Nah]", "Auto Tag [Cerca]"),
    "Tags every monkey within 6 m for you while you are It.": (
        "Taggt für dich alle Affen innerhalb von 6 m, während du It bist.",
        "Hace tag por ti a todos los monos a menos de 6 m mientras eres It.",
    ),
    "Tags every monkey near you while you are It, or always as host, also in public lobbies.": (
        "Taggt alle Affen in deiner Nähe, während du It bist, oder immer als Host, auch in öffentlichen Lobbys.",
        "Hace tag a todos los monos cercanos mientras eres It, o siempre como anfitrión, también en salas públicas.",
    ),
    "Switch it on and get close to other monkeys. It tags once every 0.8 seconds.": (
        "Schalte es ein und geh nah an andere Affen. Es taggt alle 0,8 Sekunden.",
        "Actívalo y acércate a otros monos. Hace tag cada 0,8 segundos.",
    ),
    "Tag Self": ("Tag-Selbst", "Tag a mí mismo"),
    "Makes you It (or infected) right away, also in public lobbies.": (
        "Macht dich sofort It (oder infiziert), auch in öffentlichen Lobbys.",
        "Te hace It (o infectado) al instante, también en salas públicas.",
    ),
    "Works as host (master client), like the other direct Tag mods. In other lobbies the game does not allow tagging yourself.": (
        "Funktioniert als Host (Master Client), wie die anderen direkten Tag-Mods. In anderen Lobbys erlaubt das Spiel kein Selbst-Taggen.",
        "Funciona como anfitrión (master client), como los otros mods de Tag directos. En otras salas el juego no permite hacerte tag a ti mismo.",
    ),
    "Info ESP": ("Info-ESP", "Info ESP"),
    "Shows the platform (Steam or Meta) and the FPS of every other player, also through walls.": (
        "Zeigt die Plattform (Steam oder Meta) und die FPS jedes anderen Spielers, auch durch Wände.",
        "Muestra la plataforma (Steam o Meta) y los FPS de cada otro jugador, también a través de paredes.",
    ),
    "Switch it on. The labels follow the players and stay visible behind walls.": (
        "Schalte es ein. Die Labels folgen den Spielern und bleiben hinter Wänden sichtbar.",
        "Actívalo. Las etiquetas siguen a los jugadores y se ven detrás de paredes.",
    ),
    "Tag: you must be It, or host (master client), to tag": (
        "Tag: Du musst It oder Host (Master Client) sein, um zu taggen",
        "Tag: debes ser It o anfitrión (master client) para hacer tag",
    ),
    "Bark Fly [Sticks]": ("Bark-Fliegen [Sticks]", "Vuelo Bark [Sticks]"),
    "Slingshot Bark Fly [Sticks]": ("Schleuder-Bark-Fliegen [Sticks]", "Vuelo Bark con tirachinas [Sticks]"),
    "Language": ("Sprache", "Idioma"),
    "The language of the menu and of every mod.": (
        "Die Sprache des Menüs und aller Mods.",
        "El idioma del menú y de todos los mods.",
    ),
    "Press it to choose English, Deutsch or Español.": (
        "Drücke sie, um English, Deutsch oder Español zu wählen.",
        "Púlsalo para elegir English, Deutsch o Español.",
    ),
    # Setting names used inside about texts
    "Pull Mod Power": ("Zugkraft", "Fuerza de atracción"),
    "Platform Size": ("Plattformgröße", "Tamaño de plataforma"),
    "Platform Shape": ("Plattformform", "Forma de plataforma"),
    "Platform Color": ("Plattformfarbe", "Color de plataforma"),
    "Build Color": ("Baufarbe", "Color de construcción"),
    "Brush Size": ("Pinselgröße", "Tamaño de pincel"),
    "Sound Volume": ("Sound-Lautstärke", "Volumen de sonido"),
    "Prediction Amount": ("Vorhersagemenge", "Cantidad de predicción"),
    "Turn Speed": ("Drehtempo", "Velocidad de giro"),
    "Arm Length": ("Armlänge", "Longitud de brazos"),
    "Menu Size": ("Menügröße", "Tamaño del menú"),
    "Click Volume": ("Klick-Lautstärke", "Volumen de clic"),
    "Timer Speed": ("Timer-Tempo", "Velocidad del temporizador"),
    "Sound ID": ("Sound-ID", "ID de sonido"),
    "Theme": ("Design", "Tema"),
    # Choice options
    "Slow": ("Langsam", "Lento"),
    "Normal": ("Normal", "Normal"),
    "Fast": ("Schnell", "Rápido"),
    "Insane": ("Wahnsinnig", "Demencial"),
    "Light": ("Leicht", "Ligero"),
    "Strong": ("Stark", "Fuerte"),
    "Powerful": ("Extrem", "Potente"),
    "Medium": ("Mittel", "Medio"),
    "Low": ("Niedrig", "Bajo"),
    "High": ("Hoch", "Alto"),
    "Extreme": ("Extrem", "Extremo"),
    "Default": ("Standard", "Predeterminado"),
    "Small": ("Klein", "Pequeño"),
    "Big": ("Groß", "Grande"),
    "Long": ("Lang", "Largo"),
    "Huge": ("Riesig", "Enorme"),
    "Thin": ("Dünn", "Fino"),
    "Thick": ("Dick", "Grueso"),
    "Slightly Long": ("Etwas länger", "Un poco largo"),
    "Very Long": ("Sehr lang", "Muy largo"),
    "Quiet": ("Leise", "Bajo"),
    "Loud": ("Laut", "Alto"),
    "Off": ("Aus", "Apagado"),
    "Orange": ("Orange", "Naranja"),
    "Blue": ("Blau", "Azul"),
    "Red": ("Rot", "Rojo"),
    "Green": ("Grün", "Verde"),
    "Purple": ("Lila", "Morado"),
    "Pink": ("Rosa", "Rosa"),
    "White": ("Weiß", "Blanco"),
    "Black": ("Schwarz", "Negro"),
    "Cube": ("Würfel", "Cubo"),
    "Ball": ("Kugel", "Bola"),
    "Column": ("Säule", "Columna"),
    "HyperViper": ("HyperViper", "HyperViper"),
    "ii Orange": ("ii Orange", "ii Orange"),
    "Midnight": ("Mitternacht", "Medianoche"),
    "Ocean": ("Ozean", "Océano"),
    "Forest": ("Wald", "Bosque"),
    "Bubblegum": ("Kaugummi", "Chicle"),
    "Blood": ("Blut", "Sangre"),
    "Grape": ("Traube", "Uva"),
    "Hacker": ("Hacker", "Hacker"),
    "Creamy": ("Cremig", "Suave"),
    "Click": ("Klick", "Clic"),
    "Can": ("Dose", "Lata"),
}

# Every mod name, written by hand so the menu reads like a game menu and not like a dictionary.
NAME_OVERRIDES = {
    # Fly
    "Fly [A]": ("Fliegen [A]", "Volar [A]"),
    "Trigger Fly [RT]": ("Trigger-Fliegen [RT]", "Volar con gatillo [RT]"),
    "Joystick Fly [LS]": ("Joystick-Fliegen [LS]", "Volar con palanca [LS]"),
    "Hand Fly [RG]": ("Hand-Fliegen [RG]", "Volar con la mano [RG]"),
    "Superman [Both Grips]": ("Superman [Beide Griffe]", "Superman [Ambos agarres]"),
    "Slingshot Fly [A]": ("Schleuder-Fliegen [A]", "Volar con tirachinas [A]"),
    "Iron Man [X / A]": ("Iron Man [X / A]", "Iron Man [X / A]"),
    "Jetpack [LT]": ("Jetpack [LT]", "Jetpack [LT]"),
    "Bird Fly [Flap]": ("Vogelflug [Flattern]", "Volar como pájaro [Aleteo]"),
    "Up and Down [LT / RT]": ("Auf und Ab [LT / RT]", "Subir y bajar [LT / RT]"),
    "Hover [Hold B]": ("Schweben [B halten]", "Flotar [Mantener B]"),
    "Velocity Fly [A]": ("Geschwindigkeitsflug [A]", "Vuelo por velocidad [A]"),
    "Right & Left Fly [RT / LT]": ("Rechts- & Linksflug [RT / LT]", "Vuelo derecha e izquierda [RT / LT]"),
    "Forward & Backward Fly [RT / LT]": ("Vorwärts- & Rückwärtsflug [RT / LT]", "Vuelo adelante y atrás [RT / LT]"),
    "Fly Towards Gun [RG + RT]": ("Zur Waffe fliegen [RG + RT]", "Volar hacia la pistola [RG + RT]"),
    "Noclip Fly [A]": ("Noclip-Fliegen [A]", "Volar sin clip [A]"),
    "Dash Fly [A]": ("Dash-Fliegen [A]", "Volar con dash [A]"),
    "Zero Gravity Slingshot Fly [A]": ("Schwerelos-Schleuderflug [A]", "Vuelo tirachinas sin gravedad [A]"),
    # Speed
    "Funny Movement": ("Lustige Bewegung", "Movimiento divertido"),
    "Dynamic Strafe": ("Dynamisches Strafen", "Movimiento lateral dinámico"),
    "Dash [A]": ("Dash [A]", "Dash [A]"),
    "Dash Back [X]": ("Dash zurück [X]", "Dash atrás [X]"),
    "Dash Up [B]": ("Dash nach oben [B]", "Dash hacia arriba [B]"),
    "Super Launch": ("Super-Start", "Súper impulso"),
    "Auto Run": ("Auto-Laufen", "Correr automático"),
    "Drive [LS]": ("Fahren [LS]", "Conducir [LS]"),
    "Strafe": ("Seitwärts-Strafe", "Movimiento lateral"),
    "Bunny Hop": ("Bunnyhop", "Bunnyhop"),
    "Bouncy Hands": ("Federnde Hände", "Manos elásticas"),
    "Brake [LG]": ("Bremsen [LG]", "Frenar [LG]"),
    "Reverse [X]": ("Rückwärts [X]", "Marcha atrás [X]"),
    "Speed Limit": ("Tempolimit", "Límite de velocidad"),
    "Slow Motion": ("Zeitlupe", "Cámara lenta"),
    "Fast Motion": ("Zeitraffer", "Cámara rápida"),
    "Cinematic Slow Motion": ("Kino-Zeitlupe", "Cámara lenta cinematográfica"),
    "Cinematic Fast Motion": ("Kino-Zeitraffer", "Cámara rápida cinematográfica"),
    "Launch Burst [Both Triggers]": ("Startschub [Beide Trigger]", "Impulso de lanzamiento [Ambos gatillos]"),
    "Cruise Assist": ("Tempohilfe", "Asistencia de velocidad"),
    "Side Glide [LS]": ("Seitengleiten [LS]", "Deslizamiento lateral [LS]"),
    "Hop Assist": ("Sprunghilfe", "Asistencia de salto"),
    "Soft Bounce": ("Sanfter Sprung", "Rebote suave"),
    "Anchor Movement [LG]": ("Anker-Bewegung [LG]", "Movimiento ancla [LG]"),
    "Pull Mod [Grips]": ("Zieh-Mod [Griffe]", "Mod de atracción [Agarres]"),
    "Dash Left [A]": ("Dash links [A]", "Dash izquierda [A]"),
    "Dash Right [A]": ("Dash rechts [A]", "Dash derecha [A]"),
    "Noclip Dash [A]": ("Noclip-Dash [A]", "Dash sin clip [A]"),
    "Sticky Drive [LS]": ("Klebe-Fahren [LS]", "Conducción pegajosa [LS]"),
    "Long Jump [A]": ("Weitsprung [A]", "Salto largo [A]"),
    "Ground Helper [RG]": ("Bodenhelfer [RG]", "Ayuda de suelo [RG]"),
    "Timer": ("Timer", "Temporizador"),
    "Freeze Movement": ("Bewegung einfrieren", "Congelar movimiento"),
    # Rig
    "Ghost [A]": ("Geist [A]", "Fantasma [A]"),
    "Invisible [B]": ("Unsichtbar [B]", "Invisible [B]"),
    "Reset Rig": ("Rig zurücksetzen", "Reiniciar cuerpo"),
    "Rig Gun [RG + RT]": ("Rig-Pistole [RG + RT]", "Pistola de cuerpo [RG + RT]"),
    "Grab Rig [RG]": ("Rig greifen [RG]", "Agarrar cuerpo [RG]"),
    "Rig Physics [RT]": ("Rig-Physik [RT]", "Física del cuerpo [RT]"),
    "Floating Rig": ("Schwebender Rig", "Cuerpo flotante"),
    "Draw Line [RG]": ("Linie zeichnen [RG]", "Dibujar línea [RG]"),
    "Draw Circle [RG]": ("Kreis zeichnen [RG]", "Dibujar círculo [RG]"),
    "Spin Head X": ("Kopf drehen X", "Girar cabeza X"),
    "Spin Head Y": ("Kopf drehen Y", "Girar cabeza Y"),
    "Spin Head Z": ("Kopf drehen Z", "Girar cabeza Z"),
    "Spaz Head Rotation": ("Kopf-Spaz-Drehung", "Giro loco de cabeza"),
    "Spaz Head X": ("Kopf-Spaz X", "Cabeza loca X"),
    "Spaz Head Y": ("Kopf-Spaz Y", "Cabeza loca Y"),
    "Spaz Head Z": ("Kopf-Spaz Z", "Cabeza loca Z"),
    "Spaz Head Position": ("Kopf-Spaz-Position", "Posición loca de cabeza"),
    "Random Spaz Head Rotation": ("Zufällige Kopf-Spaz-Drehung", "Giro loco aleatorio de cabeza"),
    "Random Spaz Head Position": ("Zufällige Kopf-Spaz-Position", "Posición loca aleatoria de cabeza"),
    "Decapitate Rig": ("Rig köpfen", "Decapitar cuerpo"),
    "Upside Down Head": ("Kopf kopfüber", "Cabeza al revés"),
    "Backwards Head": ("Kopf rückwärts", "Cabeza hacia atrás"),
    "Sideways Head": ("Kopf seitlich", "Cabeza de lado"),
    "Broken Neck": ("Gebrochener Hals", "Cuello roto"),
    "Head Bang": ("Kopfschlagen", "Cabezazo"),
    "Lay Down": ("Hinlegen", "Tumbarse"),
    "Flat On Back": ("Flach auf dem Rücken", "Plano boca arriba"),
    "Sideways": ("Seitwärts", "De lado"),
    "Tilt Left": ("Nach links kippen", "Inclinar a la izquierda"),
    "Tilt Right": ("Nach rechts kippen", "Inclinar a la derecha"),
    "Lean Forward": ("Nach vorne lehnen", "Inclinarse adelante"),
    "Lean Back": ("Nach hinten lehnen", "Inclinarse atrás"),
    "Butt Head": ("Kopf im Hintern", "Cabeza en el culo"),
    "Spider Crawl": ("Spinnenkriechen", "Arrastre de araña"),
    "Backwards Rig": ("Rig rückwärts", "Cuerpo hacia atrás"),
    "Upside Down Rig Full": ("Rig komplett kopfüber", "Cuerpo entero al revés"),
    "Upside Down Rig": ("Rig kopfüber", "Cuerpo al revés"),
    "Forwards Rig": ("Rig vorwärts", "Cuerpo hacia adelante"),
    "Crawling Rig": ("Kriechender Rig", "Cuerpo arrastrándose"),
    "Spaz Rig Full": ("Rig komplett im Spaz", "Cuerpo loco entero"),
    "Spin Body Y": ("Körper drehen Y", "Girar cuerpo Y"),
    "Spin Body Z": ("Körper drehen Z", "Girar cuerpo Z"),
    "Spin Body X": ("Körper drehen X", "Girar cuerpo X"),
    "Spin Body Forwards": ("Körper vorwärts drehen", "Girar cuerpo hacia adelante"),
    "Spin Body Crawling": ("Körper kriechend drehen", "Girar cuerpo arrastrándose"),
    "Upside Down Spin Bot": ("Kopfüber-Spinbot", "Spinbot al revés"),
    "Spin Bot": ("Spinbot", "Spinbot"),
    "Control Rig Rotation [Sticks]": ("Rig-Drehung steuern [Sticks]", "Controlar giro del cuerpo [Sticks]"),
    "Flip [A / B]": ("Umdrehen [A / B]", "Voltear [A / B]"),
    "Spin Rig Body": ("Rig-Körper drehen", "Girar cuerpo"),
    "Spaz Rig Body": ("Rig-Körper im Spaz", "Cuerpo loco"),
    "Reverse Rig Body": ("Rig-Körper rückwärts", "Invertir cuerpo"),
    "Upside Down Body": ("Körper kopfüber", "Cuerpo al revés"),
    "Forwards Body": ("Körper vorwärts", "Cuerpo hacia adelante"),
    "Crawling Body": ("Kriechender Körper", "Cuerpo arrastrándose"),
    "Upwards Body": ("Körper nach oben", "Cuerpo hacia arriba"),
    "Bellydance Body": ("Bauchtanz-Körper", "Cuerpo de danza del vientre"),
    "Static Body Tracking": ("Statische Körperverfolgung", "Seguimiento corporal estático"),
    "Control Body Rotation [Sticks]": ("Körperdrehung steuern [Sticks]", "Controlar giro del cuerpo [Sticks]"),
    "Rec Room Body": ("Rec-Room-Körper", "Cuerpo de Rec Room"),
    "Semi Full Body": ("Halb-Vollkörper", "Semi cuerpo completo"),
    "Freeze Body Rotation [RG]": ("Körperdrehung einfrieren [RG]", "Congelar giro del cuerpo [RG]"),
    "Spaz Rig [A]": ("Rig-Spaz [A]", "Cuerpo loco [A]"),
    "Spaz Rig Hands [A]": ("Rig-Spaz Hände [A]", "Manos locas [A]"),
    "Paralyze Rig": ("Rig lähmen", "Paralizar cuerpo"),
    "Ragdoll Rig": ("Ragdoll-Rig", "Cuerpo ragdoll"),
    "Chicken Rig": ("Hühner-Rig", "Cuerpo pollo"),
    "Amputate Rig": ("Rig amputieren", "Amputar cuerpo"),
    "Auto Dance [A]": ("Auto-Tanzen [A]", "Baile automático [A]"),
    "Auto Griddy [A]": ("Auto-Griddy [A]", "Griddy automático [A]"),
    "T Pose [A]": ("T-Pose [A]", "Pose T [A]"),
    "Helicopter [A]": ("Helikopter [A]", "Helicóptero [A]"),
    "Beyblade [A]": ("Beyblade [A]", "Beyblade [A]"),
    "Still Beyblade [A]": ("Stehendes Beyblade [A]", "Beyblade quieto [A]"),
    "Fan [A]": ("Ventilator [A]", "Ventilador [A]"),
    "Ghost Animations": ("Geister-Animationen", "Animaciones de fantasma"),
    "Minecraft Animations [A / B]": ("Minecraft-Animationen [A / B]", "Animaciones de Minecraft [A / B]"),
    "Laggy Rig": ("Lagging-Rig", "Cuerpo con lag"),
    "Flash Rig": ("Blitz-Rig", "Cuerpo flash"),
    "Double Rig": ("Doppel-Rig", "Cuerpo doble"),
    "Double Orbit Rig": ("Doppel-Orbit-Rig", "Cuerpo de doble órbita"),
    "Update Rig [A]": ("Rig aktualisieren [A]", "Actualizar cuerpo [A]"),
    "Freeze Rig Limbs": ("Rig-Glieder einfrieren", "Congelar extremidades del cuerpo"),
    "Freeze Rig Body": ("Rig-Körper einfrieren", "Congelar cuerpo"),
    "Freeze Rig": ("Rig einfrieren", "Congelar cuerpo"),
    # Gravity
    "Low Gravity": ("Geringe Schwerkraft", "Gravedad baja"),
    "Moon Gravity": ("Mondschwerkraft", "Gravedad lunar"),
    "Mars Gravity": ("Marsschwerkraft", "Gravedad de Marte"),
    "Zero Gravity": ("Schwerelosigkeit", "Gravedad cero"),
    "High Gravity": ("Hohe Schwerkraft", "Gravedad alta"),
    "Jupiter Gravity": ("Jupiterschwerkraft", "Gravedad de Júpiter"),
    "Reverse Gravity": ("Umgekehrte Schwerkraft", "Gravedad inversa"),
    "Gravity Where You Look": ("Schwerkraft in Blickrichtung", "Gravedad hacia donde miras"),
    "Gravity to Right Hand": ("Schwerkraft zur rechten Hand", "Gravedad a la mano derecha"),
    "Pulsing Gravity": ("Pulsierende Schwerkraft", "Gravedad pulsante"),
    "Feather Falling": ("Federfall", "Caída de pluma"),
    "Gentle Landing": ("Sanfte Landung", "Aterrizaje suave"),
    "Float [Hold RT]": ("Schweben [RT halten]", "Flotar [Mantener RT]"),
    "Slam Down [LT]": ("Nach unten schlagen [LT]", "Golpear abajo [LT]"),
    # Platforms
    "Platforms [Grips]": ("Plattformen [Griffe]", "Plataformas [Agarres]"),
    "Use Triggers Instead": ("Stattdessen Trigger nutzen", "Usar gatillos en su lugar"),
    "Platforms Stay 5 Seconds": ("Plattformen bleiben 5 Sekunden", "Plataformas duran 5 segundos"),
    "Rainbow Platforms": ("Regenbogen-Plattformen", "Plataformas arcoíris"),
    "Platform Outlines": ("Plattformumrisse", "Contornos de plataforma"),
    "Non-Sticky Platforms": ("Nicht klebende Plattformen", "Plataformas no pegajosas"),
    "Platform Gravity": ("Plattform-Schwerkraft", "Gravedad de plataformas"),
    "Platform Gun [RG + RT]": ("Plattform-Pistole [RG + RT]", "Pistola de plataformas [RG + RT]"),
    "Air Walk [Hold X]": ("Luft-Laufen [X halten]", "Caminar en el aire [Mantener X]"),
    "Drop Platform [A]": ("Plattform fallen lassen [A]", "Soltar plataforma [A]"),
    "Ice Trail [Grips]": ("Eis-Spur [Griffe]", "Estela de hielo [Agarres]"),
    "Big Floor Below You": ("Großer Boden unter dir", "Suelo grande bajo ti"),
    # Teleport
    "Teleport Gun [RG + RT]": ("Teleport-Pistole [RG + RT]", "Pistola de teletransporte [RG + RT]"),
    "Airstrike [RG + RT]": ("Luftschlag [RG + RT]", "Ataque aéreo [RG + RT]"),
    "Ender Pearl [Throw with LG]": ("Enderperle [Mit LG werfen]", "Perla de Ender [Lanzar con LG]"),
    "Portal Gun [RG + RT / LT]": ("Portal-Pistole [RG + RT / LT]", "Pistola de portal [RG + RT / LT]"),
    "Checkpoint [RG / A]": ("Checkpoint [RG / A]", "Punto de control [RG / A]"),
    "Advanced Checkpoints [RG / LS / A]": ("Erweiterte Checkpoints [RG / LS / A]", "Puntos de control avanzados [RG / LS / A]"),
    "C4 [RG / A]": ("C4 [RG / A]", "C4 [RG / A]"),
    "Teleport Up": ("Nach oben teleportieren", "Teletransportar arriba"),
    "Teleport Down": ("Nach unten teleportieren", "Teletransportar abajo"),
    "Right Grapple [RT]": ("Rechter Greifer [RT]", "Garfio derecho [RT]"),
    "Left Grapple [LT]": ("Linker Greifer [LT]", "Garfio izquierdo [LT]"),
    "Blink Forward [B]": ("Vorwärts-Blink [B]", "Parpadeo adelante [B]"),
    "Blink Up [X]": ("Nach oben blinken [X]", "Parpadeo arriba [X]"),
    "Rewind [Hold LG]": ("Zurückspulen [LG halten]", "Rebobinar [Mantener LG]"),
    "Save Spot 1": ("Spot 1 speichern", "Guardar punto 1"),
    "Go to Spot 1": ("Zu Spot 1 gehen", "Ir al punto 1"),
    "Save Spot 2": ("Spot 2 speichern", "Guardar punto 2"),
    "Go to Spot 2": ("Zu Spot 2 gehen", "Ir al punto 2"),
    "Save Spot 3": ("Spot 3 speichern", "Guardar punto 3"),
    "Go to Spot 3": ("Zu Spot 3 gehen", "Ir al punto 3"),
    "Undo Last Teleport": ("Letzten Teleport rückgängig", "Deshacer último teletransporte"),
    "Show Saved Spots": ("Gespeicherte Spots zeigen", "Mostrar puntos guardados"),
    # Build
    "Spawn Cube": ("Würfel spawnen", "Generar cubo"),
    "Spawn Ball": ("Kugel spawnen", "Generar bola"),
    "Spawn Column": ("Säule spawnen", "Generar columna"),
    "Spawn Wall": ("Wand spawnen", "Generar muro"),
    "Spawn Ramp": ("Rampe spawnen", "Generar rampa"),
    "Spawn Stairs": ("Treppe spawnen", "Generar escaleras"),
    "Spawn Tower": ("Turm spawnen", "Generar torre"),
    "Spawn Bridge": ("Brücke spawnen", "Generar puente"),
    "Spawn Arch": ("Bogen spawnen", "Generar arco"),
    "Spawn Room": ("Raum spawnen", "Generar sala"),
    "Spawn Parkour": ("Parkour spawnen", "Generar parkour"),
    "Throw Balls [A]": ("Bälle werfen [A]", "Lanzar bolas [A]"),
    "Air Draw [RT]": ("Luft-Zeichnen [RT]", "Dibujar en el aire [RT]"),
    "Rainbow Draw [RT]": ("Regenbogen-Zeichnen [RT]", "Dibujo arcoíris [RT]"),
    "Draw Gun [RG + RT]": ("Zeichen-Pistole [RG + RT]", "Pistola de dibujo [RG + RT]"),
    "Ball Cannon [RG + RT]": ("Kugel-Kanone [RG + RT]", "Cañón de bolas [RG + RT]"),
    "Undo Last Piece": ("Letztes Teil rückgängig", "Deshacer última pieza"),
    "Clear Builds": ("Bauten löschen", "Borrar construcciones"),
    "Clear Drawing": ("Zeichnung löschen", "Borrar dibujo"),
    # Effects
    "Left Hand Trail": ("Linke-Hand-Spur", "Estela en mano izquierda"),
    "Right Hand Trail": ("Rechte-Hand-Spur", "Estela en mano derecha"),
    "Rainbow Trails": ("Regenbogen-Spuren", "Estelas arcoíris"),
    "Breadcrumbs": ("Brotkrumen", "Migas de pan"),
    "Halo": ("Heiligenschein", "Aureola"),
    "Crown": ("Krone", "Corona"),
    "Orbiting Balls": ("Kreisende Bälle", "Bolas en órbita"),
    "Body Ring": ("Körperring", "Anillo en el cuerpo"),
    "Hand Cubes": ("Handwürfel", "Cubos en las manos"),
    "Wings": ("Flügel", "Alas"),
    "Tail": ("Schwanz", "Cola"),
    "Fireflies": ("Glühwürmchen", "Luciérnagas"),
    "Sparkle Hands": ("Funkelnde Hände", "Manos brillantes"),
    "Laser Pointers": ("Laserpointer", "Punteros láser"),
    "Jump Trajectory": ("Sprungbahn", "Trayectoria de salto"),
    "Disco Floor": ("Disco-Boden", "Pista de discoteca"),
    "Companion Cube": ("Begleiter-Würfel", "Cubo compañero"),
    "Fireworks [RT]": ("Feuerwerk [RT]", "Fuegos artificiales [RT]"),
    # World
    "Morning": ("Morgen", "Mañana"),
    "Day": ("Tag", "Día"),
    "Evening": ("Abend", "Tarde"),
    "Night": ("Nacht", "Noche"),
    "Next Time of Day": ("Nächste Tageszeit", "Siguiente hora del día"),
    "Previous Time of Day": ("Vorherige Tageszeit", "Hora anterior del día"),
    "Fast Day Cycle": ("Schneller Tageszyklus", "Ciclo diurno rápido"),
    "Reset Time": ("Zeit zurücksetzen", "Restablecer hora"),
    "Rain": ("Regen", "Lluvia"),
    "Clear Skies": ("Klarer Himmel", "Cielo despejado"),
    "No Fog": ("Kein Nebel", "Sin niebla"),
    "White Fog": ("Weißer Nebel", "Niebla blanca"),
    "Pink Fog": ("Rosa Nebel", "Niebla rosa"),
    "Blue Fog": ("Blauer Nebel", "Niebla azul"),
    "Toxic Fog": ("Giftnebel", "Niebla tóxica"),
    "Rainbow Fog": ("Regenbogennebel", "Niebla arcoíris"),
    "Fullbright": ("Vollhell", "Brillo total"),
    # Movement
    "Pico 4 Physics": ("Pico-4-Physik", "Física de Pico 4"),
    "Predictions": ("Vorhersage", "Predicción"),
    "Smooth Turn [RS]": ("Sanftes Drehen [RS]", "Giro suave [RS]"),
    "Quick 180 [RS Down]": ("Schnelle 180°-Drehung [RS runter]", "Giro rápido 180° [RS abajo]"),
    "Spin": ("Drehen", "Girar"),
    "Long Arms": ("Lange Arme", "Brazos largos"),
    "Extenders [RT]": ("Verlängerung [RT]", "Extensores [RT]"),
    "Stick Long Arms": ("Klebende lange Arme", "Brazos largos pegajosos"),
    "Multiplied Long Arms": ("Mehrfache lange Arme", "Brazos largos multiplicados"),
    "Vertical Long Arms": ("Vertikale lange Arme", "Brazos largos verticales"),
    "Horizontal Long Arms": ("Horizontale lange Arme", "Brazos largos horizontales"),
    "Slide Control": ("Rutschkontrolle", "Control de deslizamiento"),
    "Slippery Hands": ("Rutschige Hände", "Manos resbaladizas"),
    "Grippy Hands": ("Griffige Hände", "Manos con agarre"),
    "Noclip [RT]": ("Noclip [RT]", "Sin clip [RT]"),
    "Wall Walk [Grips]": ("Wandlauf [Griffe]", "Caminar por paredes [Agarres]"),
    "Legitimate Wall Walk [Grips]": ("Normaler Wandlauf [Griffe]", "Trepada normal en paredes [Agarres]"),
    "Wall Helper [RG]": ("Wandhelfer [RG]", "Ayuda de pared [RG]"),
    "Play Space Drag [Grips]": ("Spielbereich-Ziehen [Griffe]", "Arrastrar espacio de juego [Agarres]"),
    "Auto Walk [LS]": ("Auto-Laufen [LS]", "Caminar automático [LS]"),
    "Auto Funny Run [RG]": ("Auto-Spaßlauf [RG]", "Carrera divertida automática [RG]"),
    "Auto Pinch Climb [RG]": ("Auto-Pinch-Klettern [RG]", "Auto-escalada con pinza [RG]"),
    "Auto Elevator Climb [RG]": ("Auto-Aufzug-Klettern [RG]", "Auto-escalada en ascensor [RG]"),
    "Flick Jump [A]": ("Flick-Sprung [A]", "Salto con flick [A]"),
    "Throw Controllers [X / A]": ("Controller werfen [X / A]", "Lanzar controladores [X / A]"),
    "Controller Flick [X / A]": ("Controller-Flick [X / A]", "Flick con controlador [X / A]"),
    "Flip Hands": ("Hände umdrehen", "Voltear manos"),
    "Freeze Left Hand": ("Linke Hand einfrieren", "Congelar mano izquierda"),
    "Freeze Right Hand": ("Rechte Hand einfrieren", "Congelar mano derecha"),
    "Lock Height": ("Höhe sperren", "Bloquear altura"),
    "Clockwise Rotating Playspace": ("Spielbereich im Uhrzeigersinn", "Espacio de juego horario"),
    "Counter Clockwise Rotating Playspace": ("Spielbereich gegen Uhrzeigersinn", "Espacio de juego antihorario"),
    "Zero Gravity Menu": ("Schwerelosigkeits-Menü", "Menú de gravedad cero"),
    "Freeze Player in Menu": ("Spieler im Menü einfrieren", "Congelar jugador en el menú"),
    "Rumble": ("Controller-Rumble", "Vibración"),
    # Sound
    "Bass Sound Spam [RG]": ("Bass-Sound-Spam [RG]", "Spam de sonido de bajo [RG]"),
    "Metal Sound Spam [RG]": ("Metal-Sound-Spam [RG]", "Spam de sonido metálico [RG]"),
    "Wolf Sound Spam [RG]": ("Wolf-Sound-Spam [RG]", "Spam de sonido de lobo [RG]"),
    "Cat Sound Spam [RG]": ("Katzen-Sound-Spam [RG]", "Spam de sonido de gato [RG]"),
    "Turkey Sound Spam [RG]": ("Truthahn-Sound-Spam [RG]", "Spam de sonido de pavo [RG]"),
    "Frog Sound Spam [RG]": ("Frosch-Sound-Spam [RG]", "Spam de sonido de rana [RG]"),
    "Bee Sound Spam [RG]": ("Bienen-Sound-Spam [RG]", "Spam de sonido de abeja [RG]"),
    "Squeak Sound Spam [RG]": ("Quietsch-Sound-Spam [RG]", "Spam de sonido de chirrido [RG]"),
    "Okay Sound Spam [RG]": ("Okay-Sound-Spam [RG]", 'Spam de sonido "Okay" [RG]'),
    "Scream Sound Spam [RG]": ("Schrei-Sound-Spam [RG]", "Spam de sonido de grito [RG]"),
    "Slap Sound Spam [RG]": ("Ohrfeigen-Sound-Spam [RG]", "Spam de sonido de bofetada [RG]"),
    "Jmancurly Sound Spam [RG]": ("Jmancurly-Sound-Spam [RG]", "Spam de sonido Jmancurly [RG]"),
    "Random Sound Spam [RG]": ("Zufalls-Sound-Spam [RG]", "Spam de sonido aleatorio [RG]"),
    "High Pitch Sound Spam [RG]": ("Hochton-Sound-Spam [RG]", "Spam de sonido agudo [RG]"),
    "Ding Sound Spam [RG]": ("Ding-Sound-Spam [RG]", 'Spam de sonido "Ding" [RG]'),
    "Crystal Sound Spam [RG]": ("Kristall-Sound-Spam [RG]", "Spam de sonido de cristal [RG]"),
    "Piano Sound Spam [RG]": ("Klavier-Sound-Spam [RG]", "Spam de sonido de piano [RG]"),
    "Big Crystal Sound Spam [RG]": ("Großer-Kristall-Sound-Spam [RG]", "Spam de sonido de cristal grande [RG]"),
    "Pan Sound Spam [RG]": ("Pfannen-Sound-Spam [RG]", "Spam de sonido de sartén [RG]"),
    "AK-47 Sound Spam [RG]": ("AK-47-Sound-Spam [RG]", "Spam de sonido AK-47 [RG]"),
    "Siren Sound Spam [RG]": ("Sirenen-Sound-Spam [RG]", "Spam de sonido de sirena [RG]"),
    "Tick Sound Spam [RG]": ("Tick-Sound-Spam [RG]", "Spam de sonido de tic [RG]"),
    "Custom Sound Spam [RG]": ("Eigener-Sound-Spam [RG]", "Spam de sonido personalizado [RG]"),
    "Override Tap Sound": ("Tap-Sound überschreiben", "Sobrescribir sonido de toque"),
    "Custom Sound ID": ("Eigene Sound-ID", "ID de sonido personalizado"),
    "Sound ID +10": ("Sound-ID +10", "ID de sonido +10"),
    "Sound ID +50": ("Sound-ID +50", "ID de sonido +50"),
    "Sound ID -1": ("Sound-ID -1", "ID de sonido -1"),
    "Low Quality Microphone": ("Niedrige Mikrofonqualität", "Micrófono de baja calidad"),
    "High Quality Microphone": ("Hohe Mikrofonqualität", "Micrófono de alta calidad"),
    "Piano F": ("Klavier F", "Piano Fa"),
    "Piano F#": ("Klavier F#", "Piano Fa#"),
    "Piano G": ("Klavier G", "Piano Sol"),
    "Piano G#": ("Klavier G#", "Piano Sol#"),
    "Piano A": ("Klavier A", "Piano La"),
    "Piano A#": ("Klavier A#", "Piano La#"),
    "Piano B": ("Klavier B", "Piano Si"),
    "Piano C": ("Klavier C", "Piano Do"),
    "Piano C#": ("Klavier C#", "Piano Do#"),
    "Piano D": ("Klavier D", "Piano Re"),
    "Piano D#": ("Klavier D#", "Piano Re#"),
    "Piano E": ("Klavier E", "Piano Mi"),
    "Piano High F": ("Klavier hohes F", "Piano Fa alto"),
    # Microphone
    "Mute Microphone": ("Mikrofon stumm", "Silenciar micrófono"),
    "VRChat Mic Indicators [B]": ("VRChat-Mikrofonanzeigen [B]", "Indicadores de micrófono de VRChat [B]"),
    "Microphone Feedback": ("Mikrofon-Feedback", "Retroalimentación del micrófono"),
    "Reload Microphone": ("Mikrofon neu laden", "Recargar micrófono"),
    # Info Display
    "Height": ("Höhe", "Altura"),
    "Clock": ("Uhr", "Reloj"),
    "Lobby Type": ("Lobbytyp", "Tipo de sala"),
    "Distance Travelled": ("Zurückgelegte Strecke", "Distancia recorrida"),
    "Compass": ("Kompass", "Brújula"),
    "Stopwatch": ("Stoppuhr", "Cronómetro"),
    "Coordinate Overlay": ("Koordinaten-Anzeige", "Superposición de coordenadas"),
    "Playtime Overlay": ("Spielzeit-Anzeige", "Superposición de tiempo jugado"),
    "Frame Counter Overlay": ("Frame-Zähler-Anzeige", "Superposición de contador de fotogramas"),
    "Frametime Counter": ("Frametime-Zähler", "Contador de tiempo de fotograma"),
    "Average FPS Counter": ("Durchschnitts-FPS-Zähler", "Contador de FPS promedio"),
    "Memory Overlay": ("Speicher-Anzeige", "Superposición de memoria"),
    "Angle Overlay": ("Winkel-Anzeige", "Superposición de ángulo"),
    "Reset Distance": ("Distanz zurücksetzen", "Restablecer distancia"),
    # Performance
    "Low Detail Models": ("Modelle mit wenig Details", "Modelos de bajo detalle"),
    "Potato Textures": ("Kartoffel-Texturen", "Texturas de papa"),
    "No Edge Smoothing": ("Keine Kantenglättung", "Sin suavizado de bordes"),
    "Short View Distance": ("Kurze Sichtweite", "Corta distancia de visión"),
    "Mute Game": ("Spiel stumm", "Silenciar juego"),
    "Half Volume": ("Halbe Lautstärke", "Medio volumen"),
    # Menu Settings
    "Turn Everything Off": ("Alles ausschalten", "Apagar todo"),
    "ImGui Menu": ("ImGui-Menü", "Menú ImGui"),
    "Rainbow Menu": ("Regenbogen-Menü", "Menú arcoíris"),
    "Click Sound": ("Klick-Sound", "Sonido de clic"),
    "Vibration": ("Vibration", "Vibración"),
    "Right Hand Menu [B]": ("Rechtshand-Menü [B]", "Menú en mano derecha [B]"),
    "Flip Menu": ("Menü umdrehen", "Voltear menú"),
    "Outline Menu": ("Menü umranden", "Contorno del menú"),
    "Checkbox Buttons": ("Kontrollkästchen-Buttons", "Botones de casilla"),
    "Rainbow Text": ("Regenbogen-Text", "Texto arcoíris"),
    "Lowercase Mode": ("Kleinbuchstaben", "Modo minúsculas"),
    "Uppercase Mode": ("Großbuchstaben", "Modo mayúsculas"),
    "Small-Caps Text": ("Kapitälchen-Text", "Texto en versalitas"),
    "Underline Text": ("Text unterstreichen", "Texto subrayado"),
    "Strikethrough Text": ("Text durchstreichen", "Texto tachado"),
    "Hide Pointer": ("Zeiger ausblenden", "Ocultar puntero"),
    "Disable Page Number": ("Seitenzahl ausblenden", "Ocultar número de página"),
    "Disable Menu Title": ("Menütitel ausblenden", "Ocultar título del menú"),
    "Disable Disconnect Button": ("Trennen-Button ausblenden", "Ocultar botón Desconectar"),
    "Disable Search Button": ("Suche-Button ausblenden", "Ocultar botón Buscar"),
    "Disable Return Button": ("Zurück-Button ausblenden", "Ocultar botón Volver"),
    "Alphabetize Menu": ("Menü alphabetisch sortieren", "Ordenar menú alfabéticamente"),
    "Slow Gradient Fade": ("Langsames Farbverlaufs-Ausblenden", "Desvanecido lento del degradado"),
    "Flip Gradients": ("Farbverläufe umkehren", "Invertir degradados"),
    "Swap Button Colors": ("Button-Farben tauschen", "Cambiar colores de botones"),
    "Slow FPS Counter": ("Langsamer FPS-Zähler", "Contador de FPS lento"),
    "Gripless Guns": ("Waffen ohne Griff", "Pistolas sin agarre"),
    "Triggerless Guns": ("Waffen ohne Trigger", "Pistolas sin gatillo"),
    "Swap Gun Hand": ("Waffenhand tauschen", "Cambiar mano de pistola"),
    "Smooth Gun Pointer": ("Sanfter Waffen-Zeiger", "Puntero de pistola suave"),
    "Hide Enabled Mods List": ("Aktiv-Mod-Liste ausblenden", "Ocultar lista de mods activados"),
    "Hide FPS": ("FPS ausblenden", "Ocultar FPS"),
    # Streamer Mode, Stream Chat and Player Platforms
    "Streamer Mode": ("Streamer-Modus", "Modo streamer"),
    "Stream Chat [R3]": ("Stream-Chat [R3]", "Chat del stream [R3]"),
    "Player Platforms": ("Spieler-Plattformen", "Plataformas de jugadores"),
    "Stream Chat": ("Stream-Chat", "Chat del stream"),
    "Pull up": ("Hochziehen", "Tirar hacia arriba"),
    "Pull down": ("Runterdrücken", "Empujar hacia abajo"),
    "Chat offline": ("Chat offline", "Chat sin conexión"),
    "Waiting for chat...": ("Warte auf Chat...", "Esperando chat..."),
    "Tag mode: public lobby": ("Tag-Modus: öffentliche Lobby", "Modo Tag: sala pública"),
    "Hides overlays and tells the launcher when the menu is open.": (
        "Blendet Overlays aus und meldet dem Launcher, wenn das Menü offen ist.",
        "Oculta superposiciones y avisa al lanzador cuando el menú está abierto."),
    "Switch it on before streaming. The launcher hides menu frames.": (
        "Vor dem Stream einschalten. Der Launcher blendet Menüframes aus.",
        "Actívalo antes de emitir. El lanzador oculta los fotogramas del menú."),
    "Shows live YouTube or TikTok chat in front of you while R3 is held.": (
        "Zeigt YouTube- oder TikTok-Chat vor dir, solange R3 gehalten wird.",
        "Muestra el chat de YouTube o TikTok delante de ti mientras mantienes R3."),
    "Hold R3. Grab the top bar and pull up to open; let go of R3 to hide.": (
        "R3 halten. Obere Leiste greifen und hochziehen; R3 loslassen blendet aus.",
        "Mantén R3. Agarra la barra superior y tira hacia arriba; suelta R3 para ocultar."),
    "Shows Steam or Meta above every other player, or ? if unknown.": (
        "Zeigt Steam oder Meta über jedem anderen Spieler, oder ? wenn unbekannt.",
        "Muestra Steam o Meta sobre cada jugador, o ? si es desconocido."),
    "Press the small S/M icon above Illegal Mode, or switch it on here.": (
        "Drücke das kleine S/M-Symbol über Illegal Mode oder schalte es hier ein.",
        "Pulsa el icono S/M sobre Modo ilegal o actívalo aquí."),
    "Tags the monkey nearest your aim from up to 6 m, in public lobbies too.": (
        "Markiert den Affen am nächsten zum Ziel aus bis zu 6 m, auch in öffentlichen Lobbys.",
        "Marca al mono más cercano a tu mira desde hasta 6 m, también en salas públicas."),
    "Tags every monkey within 6 m at once, also in public lobbies.": (
        "Markiert alle Affen im Umkreis von 6 m auf einmal, auch in öffentlichen Lobbys.",
        "Marca a todos los monos en 6 m a la vez, también en salas públicas."),
    "Tags every monkey within 6 m for you while you are It, also in public lobbies.": (
        "Markiert alle Affen im Umkreis von 6 m für dich, während du It bist, auch in öffentlichen Lobbys.",
        "Marca a todos los monos en 6 m por ti mientras eres Tú, también en salas públicas."),
}
OVERRIDES.update(NAME_OVERRIDES)

# Strings built at runtime, so no tr("...") literal names them.
MANUAL_EXTRA = [
    "Not in a lobby",
    "LOCKED: public lobby",
    "Private lobby",
    "Modded lobby",
    "LOCKED: can't check lobby",
    "MIC ON",
    "MIC OFF",
    "N",
    "NE",
    "E",
    "SE",
    "S",
    "SW",
    "W",
    "NW",
]


def collect_keys(dump_path):
    keys = set()
    for line in open(dump_path, encoding="utf-8"):
        d = json.loads(line)
        keys.add(d["text"])
        keys.update(d.get("options", []))
    for name in SRC_FILES:
        src = open(os.path.join(os.path.dirname(__file__), "..", name), encoding="utf-8").read()
        for raw in re.findall(r'tr\("((?:[^"\\]|\\.)*)"', src):
            keys.add(json.loads('"' + raw + '"'))
    keys.update(MANUAL_EXTRA)
    keys.update(OVERRIDES)
    return keys


def load_parts():
    """Hand translations of the mod help texts, split over tools/lang_parts/part*.json."""
    folder = os.path.join(os.path.dirname(__file__), "lang_parts")
    all_parts = {}
    if not os.path.isdir(folder):
        return all_parts
    for name in sorted(os.listdir(folder)):
        if not (name.startswith("part") and name.endswith(".json")):
            continue
        data = json.load(open(os.path.join(folder, name), encoding="utf-8"))
        for en, value in data.items():
            if not isinstance(value, dict) or not value.get("de") or not value.get("es"):
                raise SystemExit(f"bad translation for {en!r} in {name}")
            if en in all_parts:
                raise SystemExit(f"duplicate translation for {en!r} in {name}")
            all_parts[en] = (value["de"], value["es"])
    return all_parts


def wanted_for_machine(key):
    if key in SKIP or key in OVERRIDES or key == "":
        return False
    if "\n" in key:
        raise SystemExit(f"newline in key: {key!r}")
    return any(c.isalpha() and ord(c) < 128 for c in key)


def google(lines, tl):
    q = urllib.parse.quote("\n".join(lines))
    url = f"https://translate.googleapis.com/translate_a/single?client=gtx&sl=en&tl={tl}&dt=t&q={q}"
    last = None
    for attempt in range(5):
        try:
            with urllib.request.urlopen(url, timeout=30) as r:
                data = json.load(r)
            text = "".join(seg[0] for seg in data[0]).replace("\u200b", "")
            out = text.split("\n")
            if len(out) != len(lines):
                raise ValueError(f"line count {len(out)} != {len(lines)}")
            return [x.strip() for x in out]
        except Exception as e:  # noqa: BLE001 - network and format errors both just retry
            last = e
            time.sleep(1.5 * (attempt + 1))
    raise RuntimeError(f"translate failed: {last}") from last


def translate_all(strings, tl, cache):
    done = 0
    todo = []
    for s in sorted(strings):
        if tl + "\0" + s in cache:
            continue
        todo.append(s)
    batch, size = [], 0
    batches = []
    for s in todo:
        if batch and (len(batch) >= 40 or size + len(s) > 3000):
            batches.append(batch)
            batch, size = [], 0
        batch.append(s)
        size += len(s) + 1
    if batch:
        batches.append(batch)
    for batch in batches:
        try:
            result = google(batch, tl)
        except Exception:
            result = []
            for s in batch:
                result.append(google([s], tl)[0])
                time.sleep(0.15)
        for s, t in zip(batch, result):
            cache[tl + "\0" + s] = t
        done += len(batch)
        with open(CACHE + ".tmp", "w", encoding="utf-8") as f:
            json.dump(cache, f, ensure_ascii=False, indent=0)
        os.replace(CACHE + ".tmp", CACHE)
        if len(batches) > 1:
            print(f"  {tl}: {done}/{len(todo)}", flush=True)
            time.sleep(0.2)


PLACEHOLDER = re.compile(r"%[-+ #0-9.]*[a-zA-Z%]")


def placeholders(s):
    return sorted(x for x in PLACEHOLDER.findall(s) if x != "%%")


def cpp(s):
    return '"' + s.replace("\\", "\\\\").replace('"', '\\"') + '"'


def main():
    if len(sys.argv) != 2:
        raise SystemExit(__doc__)
    keys = collect_keys(sys.argv[1])
    machine = sorted(k for k in keys if wanted_for_machine(k))
    print(f"{len(keys)} keys, {len(machine)} from machine translation, {len(OVERRIDES)} manual")

    parts = load_parts()
    # Numbers, FPS and Hz need no translator; everything else must be in tools/lang_parts/.
    machine_ok = {"0.1x", "0.5x", "0.75x", "1.25x", "1.5x", "2x", "FPS", "Hz"}
    leftover = [k for k in machine if k not in parts and k not in machine_ok]
    if leftover:
        print("Keys without a hand translation (add them to tools/lang_parts/):", file=sys.stderr)
        for k in leftover:
            print("  ", repr(k), file=sys.stderr)
        raise SystemExit(1)

    cache = json.load(open(CACHE, encoding="utf-8")) if os.path.exists(CACHE) else {}
    for tl in ("de", "es"):
        translate_all(set(machine) - set(parts), tl, cache)

    missing = []
    rows = []
    # Keys without a machine text keep an identity row when they contain letters (for hasTranslation),
    # except the native language names.
    for k in sorted(keys):
        if k in SKIP:
            continue
        if k in OVERRIDES:
            de, es = OVERRIDES[k]
        elif k in parts:
            de, es = parts[k]
        elif k in machine:
            de, es = cache["de\0" + k], cache["es\0" + k]
            if not de or not es:
                missing.append((k, "empty translation"))
                de, es = de or k, es or k
            if placeholders(k) != placeholders(de):
                missing.append((k, f"DE placeholders {placeholders(k)} != {placeholders(de)}"))
            if placeholders(k) != placeholders(es):
                missing.append((k, f"ES placeholders {placeholders(k)} != {placeholders(es)}"))
        else:
            if any(c.isalpha() for c in k):
                de, es = k, k
            else:
                continue
        rows.append((k, de, es))
    if missing:
        for k, why in missing:
            print("PLACEHOLDER PROBLEM:", why, repr(k), file=sys.stderr)
        raise SystemExit(1)

    with open(OUT, "w", encoding="utf-8") as f:
        f.write("// Generated by tools/gen_lang.py. Do not edit by hand.\n")
        f.write("// The menu, categories, mod names and options are hand-written; the mod help texts\n")
        f.write("// are hand translations in tools/lang_parts/; only numbers, FPS and Hz come from\n")
        f.write("// Google Translate. See tools/gen_lang.py.\n")
        f.write("constexpr Entry kTranslations[] = {\n")
        for k, de, es in rows:
            f.write(f"    {{{cpp(k)}, {cpp(de)}, {cpp(es)}}},\n")
        f.write("};\n")
    print(f"wrote {len(rows)} entries to {os.path.normpath(OUT)}")


if __name__ == "__main__":
    main()
