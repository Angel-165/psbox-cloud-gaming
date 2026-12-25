// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
#include "loft/loft_faq.h"

#include "platform/platform.h"

#include <algorithm>
#include <cctype>
#include <thread>

namespace xc::loft {
namespace {

std::string normalizeLangTag(const std::string& raw) {
    std::string out;
    out.reserve(raw.size());
    for (char c : raw) {
        if (c == '_') out.push_back('-');
        else if (c != ' ' && c != '\t') out.push_back(c);
    }
    const auto dash = out.find('-');
    if (dash == std::string::npos) {
        std::transform(out.begin(), out.end(), out.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return out;
    }
    std::string lang = out.substr(0, dash);
    std::string region = out.substr(dash + 1);
    std::transform(lang.begin(), lang.end(), lang.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    std::transform(region.begin(), region.end(), region.begin(),
                   [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    return lang + "-" + region;
}

const FaqTranslation* findTranslation(const FaqEntry& entry, const std::string& targetTag) {
    const std::string norm = normalizeLangTag(targetTag);
    if (auto it = entry.translations.find(norm); it != entry.translations.end()) {
        return &it->second;
    }
    // Try base language match (e.g. "pt" for "pt-BR").
    const auto dash = norm.find('-');
    const std::string base = (dash == std::string::npos) ? norm : norm.substr(0, dash);
    for (const auto& [k, v] : entry.translations) {
        const std::string kn = normalizeLangTag(k);
        const auto kdash = kn.find('-');
        const std::string kbase = (kdash == std::string::npos) ? kn : kn.substr(0, kdash);
        if (kbase == base) return &v;
    }
    return nullptr;
}

} // namespace

LoftFaqStore::LoftFaqStore() : entries_(embeddedFallbackEntries()) {}

std::string LoftFaqStore::cachePath() const {
    if (!cachePathOverride_.empty()) return cachePathOverride_;
    const std::string dir = platform::dataDir();
    return dir.empty() ? std::string() : (dir + "/loft-faq-cache.json");
}

std::vector<FaqEntry> LoftFaqStore::embeddedFallbackEntries() {
    auto mk = [](const char* slug, const char* cat, int order,
                 std::initializer_list<std::pair<const char*, FaqTranslation>> trans) {
        FaqEntry e;
        e.slug = slug;
        e.category = cat;
        e.sortOrder = order;
        for (const auto& [lang, pair] : trans) {
            e.translations[lang] = pair;
        }
        return e;
    };

    return {
        mk("earn_gold", "gold", 10, {
            {"pt-BR", {"Como conseguir PSBox Gold?",
                       "Você ganha +1 PSBox Gold a cada 5 minutos usando o app — seja transmitindo seus "
                       "próprios jogos ou deixando aberto (AFK).\n\n"
                       "Todos os minigames (UM, Kart, TCG e Poker) também oferecem bonificação em PSBox Gold, "
                       "além da Roleta Diária e dos presentes entregues na porta do Loft.\n\n"
                       "Você também pode ganhar mais PSBox Gold ao realizar doações para apoiar o projeto "
                       "(Apoiar o Projeto)."}},
            {"en", {"How do I earn PSBox Gold?",
                    "You earn +1 PSBox Gold every 5 minutes using the app — whether streaming your own "
                    "games or leaving it open (AFK).\n\n"
                    "Every minigame (UM, Kart, TCG, and Poker) also grants PSBox Gold bonuses, alongside "
                    "the Daily Wheel and gifts delivered at the Loft door.\n\n"
                    "You can also earn more PSBox Gold by making donations to support the project "
                    "(Support the Project)."}},
            {"es", {"¿Cómo conseguir PSBox Gold?",
                    "Ganas +1 PSBox Gold cada 5 minutos usando la app (jugando o AFK).\n\n"
                    "Todos los minijuegos (UM, Kart, TCG y Poker) ofrecen bonificación en PSBox Gold, "
                    "además de la Ruleta Diaria, regalos y donaciones (Apoyar el proyecto)."}},
            {"fr", {"Comment gagner des PSBox Gold ?",
                    "Vous gagnez +1 PSBox Gold toutes les 5 minutes d'utilisation (streaming ou AFK).\n\n"
                    "Tous les mini-jeux (UM, Kart, TCG et Poker), la Roue Quotidienne, les cadeaux et "
                    "les dons rapportent aussi des PSBox Gold."}},
            {"de", {"Wie bekomme ich PSBox Gold?",
                    "Du erhältst +1 PSBox Gold alle 5 Minuten (Streaming oder AFK).\n\n"
                    "Alle Minispiele (UM, Kart, TCG und Poker), Glücksrad, Geschenke und Spenden "
                    "geben ebenfalls PSBox Gold."}},
            {"it", {"Come ottengo PSBox Gold?",
                    "Guadagni +1 PSBox Gold ogni 5 minuti di utilizzo (streaming o AFK).\n\n"
                    "Tutti i minigiochi (UM, Kart, TCG e Poker), Ruota Giornaliera, regali e donazioni "
                    "assegnano PSBox Gold."}},
            {"ko", {"PSBox Gold는 어떻게 얻나요?",
                    "앱 사용 중 5분마다 +1 PSBox Gold를 획득합니다(스트리밍 또는 AFK).\n\n"
                    "모든 미니게임(UM, Kart, TCG, Poker), 일일 룰렛, 선물, 후원으로도 얻을 수 있습니다."}},
        }),
        mk("use_gold", "gold", 20, {
            {"pt-BR", {"Para que serve o PSBox Gold?",
                       "O PSBox Gold é a moeda principal do Loft:\n"
                       "• Comprar móveis, decorações, comidas e bebidas na Loja do Loft.\n"
                       "• Personalizar seu avatar com roupas, fantasias sazonais, cabelos, chapéus e acessórios.\n"
                       "• Comprar pacotes de Booster (8 cartas) e cartas semanais do PSBox TCG.\n"
                       "• Converter em fichas de Poker (1 PSBox Gold = 1.000 fichas) e resgatar de volta quando quiser."}},
            {"en", {"What is PSBox Gold used for?",
                    "PSBox Gold is the main currency in the Loft:\n"
                    "• Buy furniture, decor, food, and drinks in the Loft Shop.\n"
                    "• Customize your avatar with outfits, seasonal costumes, hair, hats, and accessories.\n"
                    "• Buy TCG Booster packs (8 cards) and weekly showcase cards.\n"
                    "• Convert into Poker chips (1 PSBox Gold = 1,000 chips) and cash back anytime."}},
            {"es", {"¿Para qué sirve el PSBox Gold?",
                    "• Comprar muebles, decoración, comidas y bebidas en la tienda.\n"
                    "• Personalizar tu avatar con ropa, disfraces, peinados y accesorios.\n"
                    "• Comprar sobres de TCG (8 cartas) y cartas semanales.\n"
                    "• Convertir en fichas de Poker (1 PSBox Gold = 1.000 fichas)."}},
            {"fr", {"À quoi servent les PSBox Gold ?",
                    "• Acheter des meubles, décorations, plats et boissons.\n"
                    "• Personnaliser votre avatar (tenues, costumes, accessoires).\n"
                    "• Acheter des boosters TCG (8 cartes).\n"
                    "• Convertir en jetons de Poker (1 PSBox Gold = 1 000 jetons)."}},
            {"de", {"Wofür wird PSBox Gold verwendet?",
                    "• Möbel, Deko, Essen und Getränke im Shop kaufen.\n"
                    "• Avatar mit Outfits, Kostümen und Accessoires anpassen.\n"
                    "• TCG-Boosterpacks (8 Karten) kaufen.\n"
                    "• In Poker-Chips tauschen (1 PSBox Gold = 1.000 Chips)."}},
            {"it", {"A cosa serve PSBox Gold?",
                    "• Acquistare mobili, decorazioni, cibo e bevande nel negozio.\n"
                    "• Personalizzare l'avatar con abiti, costumi e accessori.\n"
                    "• Acquistare booster TCG (8 carte).\n"
                    "• Convertire in fiches da Poker (1 PSBox Gold = 1.000 fiches)."}},
            {"ko", {"PSBox Gold는 어디에 사용하나요?",
                    "• 가구, 장식, 음식 및 음료 구매.\n"
                    "• 의상, 코스튬, 헤어, 액세서리로 아바타 꾸미기.\n"
                    "• TCG 부스터 팩(8장) 및 주간 카드 구매.\n"
                    "• Poker 칩 교환(1 PSBox Gold = 1,000칩)."}},
        }),
        mk("coop_friends", "multiplayer", 30, {
            {"pt-BR", {"Como criar uma partida multiplayer para jogos local co-op?",
                       "1. Abra o Menu do Loft → Multiplayer → Criar Sala e passe o código de 4 dígitos para o amigo.\n"
                       "2. Com o amigo dentro da sala, interaja com a TV ou com o sofá e inicie a transmissão do jogo.\n"
                       "3. O outro jogador poderá se juntar à partida interagindo com a TV também (ele entra como P2 "
                       "enquanto o anfitrião fica como P1).\n\n"
                       "Na mesma sala vocês também podem jogar UM e Poker em mesas independentes, duelar no TCG, "
                       "disputar corridas de Kart e compartilhar comidas e bebidas!"}},
            {"en", {"How do I create a multiplayer match for local co-op games?",
                    "1. Open the Loft Menu → Multiplayer → Create Room and share the 4-digit code with your friend.\n"
                    "2. Once your friend joins, interact with the TV or the sofa and start the game stream.\n"
                    "3. The other player can join the match by interacting with the TV as well (joining as P2 while "
                    "the host stays P1).\n\n"
                    "In the same room you can also play UM and Poker on independent tables, duel in TCG, race in "
                    "Kart, and share food and drinks!"}},
            {"es", {"¿Cómo crear una partida multijugador para juegos cooperativos locales?",
                    "1. Abre el menú del Loft → Multijugador → Crear sala y pasa el código de 4 dígitos a tu amigo.\n"
                    "2. Cuando entre, interactúa con el TV o el sofá e inicia la transmisión del juego.\n"
                    "3. El otro jugador podrá unirse interactuando también con el TV (P2 / host P1)."}},
            {"fr", {"Comment créer une partie multijoueur en coop local ?",
                    "1. Ouvrez le menu du Loft → Multijoueur → Créer un salon et envoyez le code à 4 chiffres.\n"
                    "2. Interagissez avec la TV ou le canapé et lancez le jeu.\n"
                    "3. L'autre joueur rejoint via la TV (P2 / hôte P1)."}},
            {"de", {"Wie erstelle ich ein Multiplayer-Match für lokales Koop?",
                    "1. Loft-Menü → Multiplayer → Raum erstellen und 4-stelligen Code teilen.\n"
                    "2. Mit dem TV oder Sofa interagieren und Stream starten.\n"
                    "3. Der andere Spieler tritt über den TV bei (P2 / Host P1)."}},
            {"it", {"Come creare una partita multiplayer per giochi co-op locali?",
                    "1. Menu del Loft → Multigiocatore → Crea stanza e condividi il codice a 4 cifre.\n"
                    "2. Interagisci con la TV o il divano e avvia lo streaming.\n"
                    "3. L'altro giocatore si unisce tramite la TV (P2 / host P1)."}},
            {"ko", {"로컬 협동 게임용 멀티플레이어 매치는 어떻게 만드나요?",
                    "1. Loft 메뉴 → 멀티플레이어 → 방 만들기에서 4자리 코드를 친구에게 공유하세요.\n"
                    "2. TV나 소파와 상호작용하여 스트리밍을 시작하세요.\n"
                    "3. 상대 플레이어도 TV와 상호작용해 참가합니다(호스트 P1 / 참가자 P2)."}},
        }),
        mk("poker_chips", "minigames", 40, {
            {"pt-BR", {"Como funcionam as fichas do Poker?",
                       "Cada mesa de Poker pode ser iniciada no modo Casual (fichas gratuitas, sem apostas) "
                       "ou Com Apostas (online, fichas persistentes vinculadas à conta).\n\n"
                       "A conversão é sempre 1 PSBox Gold = 1.000 fichas (e 1.000 fichas = 1 PSBox Gold). "
                       "Fichas fracionárias ficam guardadas na sua carteira de Poker. Ao sair voluntariamente "
                       "de uma mesa com apostas, suas fichas disponíveis voltam para a carteira enquanto o que "
                       "já foi apostado continua em disputa na mão atual."}},
            {"en", {"How do Poker chips work?",
                    "Each Poker table can start in Casual mode (free chips, no stakes) or Stakes mode "
                    "(online, persistent chips tied to your account).\n\n"
                    "The exchange rate is always 1 PSBox Gold = 1,000 chips (and 1,000 chips = 1 PSBox Gold). "
                    "Leftover chips stay in your Poker wallet."}},
            {"es", {"¿Cómo funcionan las fichas de Poker?",
                    "Cada mesa puede ser Casual (gratis) o Con Apuestas (online). Conversión: 1 PSBox Gold = 1.000 fichas."}},
            {"fr", {"Comment fonctionnent les jetons de Poker ?",
                    "Chaque table peut être en mode Détente ou Avec mises. Taux : 1 PSBox Gold = 1 000 jetons."}},
            {"de", {"Wie funktionieren Poker-Chips?",
                    "Casual (kostenlos) oder Mit Einsatz (online). Kurs: 1 PSBox Gold = 1.000 Chips."}},
            {"it", {"Come funzionano le fiches del Poker?",
                    "Casual (gratis) o Con puntate (online). Cambio: 1 PSBox Gold = 1.000 fiches."}},
            {"ko", {"Poker 칩은 어떻게 작동하나요?",
                    "캐주얼(무료) 또는 베팅(온라인). 환율: 1 PSBox Gold = 1,000칩."}},
        }),
        mk("tcg_boosters", "minigames", 50, {
            {"pt-BR", {"Como funciona o PSBox TCG e os Boosters?",
                       "Cada pacote de Booster contém 8 cartas, com a carta mais rara revelada sempre por "
                       "último. Abra seus pacotes diretamente do inventário com animação de flip e "
                       "arraste cada carta para o lado para revelar a próxima.\n\n"
                       "Monte seu grimório de 30 cartas, duele contra a IA ou enfrente amigos na Arena Online "
                       "(fila casual ou código PIN de 4 dígitos)."}},
            {"en", {"How do PSBox TCG and Boosters work?",
                    "Each Booster pack contains 8 cards, with the rarest card revealed last. "
                    "Open packs from your inventory, flip cards, and swipe to reveal the next.\n\n"
                    "Build a 30-card deck and battle AI or friends in the Online Arena."}},
            {"es", {"¿Cómo funcionan PSBox TCG y los sobres?",
                    "Cada sobre tiene 8 cartas; la más rara sale al final. Ábrelos desde el inventario."}},
            {"fr", {"Comment fonctionnent PSBox TCG et les boosters ?",
                    "Chaque booster contient 8 cartes, la plus rare en dernier."}},
            {"de", {"Wie funktionieren PSBox TCG und Booster?",
                    "Jedes Booster enthält 8 Karten; die seltenste kommt zuletzt."}},
            {"it", {"Come funzionano PSBox TCG e i booster?",
                    "Ogni bustina contiene 8 carte, la più rara viene svelata per ultima."}},
            {"ko", {"PSBox TCG와 부스터 팩은 어떻게 작동하나요?",
                    "각 부스터 팩에는 8장의 카드가 들어 있으며 가장 희귀한 카드가 마지막에 나옵니다."}},
        }),
        mk("gifts_events", "loft", 60, {
            {"pt-BR", {"Como funcionam Presentes e Itens Sazonais?",
                       "Quando você recebe um presente, uma caixa aparece perto da porta do seu Loft. "
                       "Interaja com ela para resgatar Gold, móveis, fantasias, cartas ou pacotes de Booster.\n\n"
                       "A loja é dinâmica: itens sazonais entram e saem automaticamente em datas especiais "
                       "e novos itens são baixados sob demanda sem precisar reinstalar o app."}},
            {"en", {"How do Gifts and Seasonal Items work?",
                    "When you receive a gift, a box appears near your Loft door. Interact to claim Gold, "
                    "furniture, costumes, cards, or Booster packs.\n\n"
                    "The shop is dynamic: seasonal items appear on special dates and new items download "
                    "on demand without reinstalling the app."}},
            {"es", {"¿Cómo funcionan los regalos y artículos de temporada?",
                    "Los regalos aparecen junto a la puerta del Loft y los artículos nuevos se descargan automáticamente."}},
            {"fr", {"Comment fonctionnent les cadeaux et objets saisonniers ?",
                    "Les cadeaux apparaissent près de la porte du Loft et les nouveautés se téléchargent automatiquement."}},
            {"de", {"Wie funktionieren Geschenke und saisonale Items?",
                    "Geschenke erscheinen an der Tür; neue Items werden automatisch heruntergeladen."}},
            {"it", {"Come funzionano regali e oggetti stagionali?",
                    "I regali compaiono alla porta e i nuovi oggetti si scaricano automaticamente."}},
            {"ko", {"선물과 시즌 아이템은 어떻게 작동하나요?",
                    "선물은 문 앞에 도착하며 새 시즌 아이템은 자동으로 다운로드됩니다."}},
        }),
        mk("controls_ds", "loft", 70, {
            {"pt-BR", {"Controles, Mouse e Modo Duas Telas (Android DS)",
                       "O PSBox Loft funciona com controle físico, teclado/mouse e touchscreen:\n"
                       "• No PC/Linux, você pode usar o cursor do mouse para posicionar móveis no modo Design.\n"
                       "• Em consoles Android DS, os minigames usam a tela superior para o campo/mesa e a "
                       "tela inferior para sua mão, controles e saldo de PSBox Gold.\n"
                       "• Este FAQ é exibido completo em uma única tela para facilitar a leitura em qualquer aparelho."}},
            {"en", {"Controls, Mouse, and Dual-Screen Mode (Android DS)",
                    "PSBox Loft supports gamepads, keyboard/mouse, and touchscreens:\n"
                    "• On PC/Linux, use the mouse cursor to place furniture in Design mode.\n"
                    "• On dual-screen Android devices (DS), minigames show the table on top and your hand "
                    "and controls on the bottom.\n"
                    "• This FAQ stays unified on a single screen for easy reading on every device."}},
            {"es", {"Controles, ratón y modo doble pantalla (Android DS)",
                    "Compatible con mando, teclado/ratón y táctil. Este FAQ se muestra completo en una sola pantalla."}},
            {"fr", {"Contrôles, souris et mode double écran (Android DS)",
                    "Compatible manette, clavier/souris et tactile. Cette FAQ reste sur un seul écran."}},
            {"de", {"Steuerung, Maus und Dual-Screen-Modus (Android DS)",
                    "Unterstützt Gamepad, Maus/Tastatur und Touch. Dieses FAQ bleibt auf einem Bildschirm."}},
            {"it", {"Comandi, mouse e modalità doppio schermo (Android DS)",
                    "Supporta gamepad, mouse/tastiera e touch. Questa FAQ resta su un unico schermo."}},
            {"ko", {"컨트롤러, 마우스 및 듀얼 스크린 모드(Android DS)",
                    "게임패드, 키보드/마우스, 터치를 모두 지원하며 FAQ는 한 화면에 표시됩니다."}},
        }),
        mk("supported_devices", "general", 75, {
            {"pt-BR", {"O PSBox está disponível em quais dispositivos?",
                       "O PSBox Cloud Gaming está disponível para:\n"
                       "• PlayStation 5 e PlayStation 4\n"
                       "• Windows e Linux / Steam Deck\n"
                       "• Android (celulares, Android TV e portáteis de duas telas)\n"
                       "• macOS (Apple Silicon) e iOS (sideload experimental)\n"
                       "• TVs LG webOS (Homebrew)"}},
            {"en", {"Which devices is PSBox available on?",
                    "PSBox Cloud Gaming is available on:\n"
                    "• PlayStation 5 and PlayStation 4\n"
                    "• Windows and Linux / Steam Deck\n"
                    "• Android (phones, Android TV, and dual-screen handhelds)\n"
                    "• macOS (Apple Silicon) and iOS (experimental sideload)\n"
                    "• LG webOS TVs (Homebrew)"}},
            {"es", {"¿En qué dispositivos está disponible PSBox?",
                    "PS5, PS4, Windows, Linux / Steam Deck, Android (móviles, TV y doble pantalla), macOS, iOS y LG webOS."}},
            {"fr", {"Sur quels appareils PSBox est-il disponible ?",
                    "PS5, PS4, Windows, Linux / Steam Deck, Android (mobile, TV et double écran), macOS, iOS et LG webOS."}},
            {"de", {"Auf welchen Geräten ist PSBox verfügbar?",
                    "PS5, PS4, Windows, Linux / Steam Deck, Android (Handy, TV und Dual-Screen), macOS, iOS und LG webOS."}},
            {"it", {"Su quali dispositivi è disponibile PSBox?",
                    "PS5, PS4, Windows, Linux / Steam Deck, Android (smartphone, TV e doppio schermo), macOS, iOS e LG webOS."}},
            {"ko", {"PSBox는 어떤 기기에서 사용할 수 있나요?",
                    "PS5, PS4, Windows, Linux / Steam Deck, Android(휴대폰, TV, 듀얼 스크린), macOS, iOS, LG webOS."}},
        }),
        mk("new_services", "general", 80, {
            {"pt-BR", {"Você vai adicionar novos serviços de streaming?",
                       "Sim! Além do Xbox Cloud Gaming / Remote Play e GeForce NOW, o Steam Remote Play "
                       "já está no roadmap e também estamos estudando outros candidatos de streaming."}},
            {"en", {"Will you add new streaming services?",
                    "Yes! Alongside Xbox Cloud Gaming / Remote Play and GeForce NOW, Steam Remote Play "
                    "is on the roadmap and we are studying other streaming candidates as well."}},
            {"es", {"¿Vas a añadir nuevos servicios de streaming?",
                    "¡Sí! Además de Xbox Cloud Gaming / Remote Play y GeForce NOW, Steam Remote Play está en el roadmap."}},
            {"fr", {"Allez-vous ajouter de nouveaux services de streaming ?",
                    "Oui ! En plus de Xbox Cloud Gaming / Remote Play et GeForce NOW, Steam Remote Play est prévu."}},
            {"de", {"Wird es neue Streaming-Dienste geben?",
                    "Ja! Neben Xbox Cloud Gaming / Remote Play und GeForce NOW steht Steam Remote Play auf der Roadmap."}},
            {"it", {"Aggiungerete nuovi servizi di streaming?",
                    "Sì! Oltre a Xbox Cloud Gaming / Remote Play e GeForce NOW, Steam Remote Play è nella roadmap."}},
            {"ko", {"새로운 스트리밍 서비스도 추가되나요?",
                    "네! Xbox Cloud Gaming / Remote Play 및 GeForce NOW 외에 Steam Remote Play가 로드맵에 있습니다."}},
        }),
        mk("is_it_free", "general", 85, {
            {"pt-BR", {"Eu preciso pagar para usar o PSBox?",
                       "Não! O PSBox é gratuito e de código aberto. Você só precisa de uma conta/assinatura "
                       "nos serviços de streaming escolhidos (Xbox Game Pass/jogos grátis ou GeForce NOW Free/pago).\n\n"
                       "As doações são totalmente opcionais e ainda concedem PSBox Gold no Loft como agradecimento."}},
            {"en", {"Do I need to pay to use PSBox?",
                    "No! PSBox is free and open-source. You only need an account/subscription for the "
                    "streaming services you choose to use (Xbox Game Pass / free games or GeForce NOW).\n\n"
                    "Donations are completely optional and also grant PSBox Gold in the Loft as a thank you."}},
            {"es", {"¿Necesito pagar para usar PSBox?",
                    "¡No! PSBox es gratuito y de código abierto. Solo necesitas tu cuenta/suscripción de Xbox o GeForce NOW."}},
            {"fr", {"Dois-je payer pour utiliser PSBox ?",
                    "Non ! PSBox est gratuit et open source. Seul votre compte Xbox ou GeForce NOW est requis."}},
            {"de", {"Muss ich für PSBox bezahlen?",
                    "Nein! PSBox ist kostenlos und Open Source. Du brauchst nur dein Xbox- oder GeForce NOW-Konto."}},
            {"it", {"Devo pagare per usare PSBox?",
                    "No! PSBox è gratuito e open source. Serve solo il tuo account Xbox o GeForce NOW."}},
            {"ko", {"PSBox를 사용하려면 결제해야 하나요?",
                    "아니요! PSBox는 무료 오픈 소스입니다. Xbox 또는 GeForce NOW 계정만 있으면 됩니다."}},
        }),
    };
}

bool LoftFaqStore::parsePayloadInto(const json::Value& payload, std::vector<FaqEntry>& outEntries, int64_t& outVersion) const {
    if (!payload.isObject()) return false;
    const auto& arr = payload["entries"];
    if (!arr.isArray()) return false;

    std::vector<FaqEntry> parsed;
    for (size_t i = 0; i < arr.size(); ++i) {
        const auto& item = arr[i];
        if (!item.isObject()) continue;
        FaqEntry e;
        e.slug = item["slug"].str();
        e.category = item["category"].str();
        if (e.category.empty()) e.category = "general";
        e.sortOrder = static_cast<int>(item["sortOrder"].asInt(static_cast<int64_t>(i * 10)));
        e.updated = item["updated"].asInt(0);
        const auto& trans = item["translations"];
        if (trans.isObject()) {
            for (const auto& [rawLang, pair] : trans.members()) {
                if (!pair.isObject()) continue;
                FaqTranslation t;
                t.question = pair["question"].str();
                t.answer = pair["answer"].str();
                if (!t.question.empty() && !t.answer.empty()) {
                    e.translations[normalizeLangTag(rawLang)] = std::move(t);
                }
            }
        }
        if (!e.slug.empty() && !e.translations.empty()) {
            parsed.push_back(std::move(e));
        }
    }
    if (parsed.empty()) return false;
    std::stable_sort(parsed.begin(), parsed.end(), [](const FaqEntry& a, const FaqEntry& b) {
        return a.sortOrder < b.sortOrder;
    });
    outEntries = std::move(parsed);
    outVersion = payload["version"].asInt(1);
    return true;
}

bool LoftFaqStore::loadCache() {
    cacheLoaded_ = true;
    const std::string path = cachePath();
    if (path.empty()) return false;
    std::string raw;
    if (!platform::readFile(path, raw) || raw.empty()) return false;
    auto parsed = json::parse(raw);
    if (!parsed || !parsed->isObject()) return false;
    std::vector<FaqEntry> loaded;
    int64_t ver = 0;
    if (!parsePayloadInto(*parsed, loaded, ver)) return false;
    entries_ = std::move(loaded);
    version_ = ver;
    etag_ = (*parsed)["_etag"].str();
    hasServerData_ = true;
    lastStatus_ = "cache";
    return true;
}

void LoftFaqStore::saveCache(const json::Value& payload) const {
    const std::string path = cachePath();
    if (path.empty()) return;
    json::Value stored = payload;
    if (!etag_.empty()) stored.set("_etag", etag_);
    platform::writeFileAtomic(path, stored.dump());
}

bool LoftFaqStore::applyServerPayload(const json::Value& payload, const std::string& etag) {
    std::vector<FaqEntry> loaded;
    int64_t ver = 0;
    if (!parsePayloadInto(payload, loaded, ver)) return false;
    entries_ = std::move(loaded);
    version_ = ver;
    if (!etag.empty()) etag_ = etag;
    else etag_ = "\"faq-" + std::to_string(ver) + "\"";
    hasServerData_ = true;
    lastStatus_ = "synced";
    saveCache(payload);
    return true;
}

void LoftFaqStore::syncIfNeeded(int64_t serverVersion, const Fetch& fetch, bool force) {
    if (!fetch || pending_) return;
    if (!cacheLoaded_) loadCache();
    if (!force && serverVersion <= 0) return;
    if (!force && version_ == serverVersion) return;

    auto task = std::make_shared<PendingFetch>();
    task->force = force;
    pending_ = task;
    lastStatus_ = "syncing";
    const std::string currentEtag = force ? std::string() : etag_;
    std::thread([task, fetch, currentEtag]() {
        auto req = json::Value::object();
        req.set("faq", currentEtag);
        task->response = fetch(std::move(req));
        task->done.store(true, std::memory_order_release);
    }).detach();
}

bool LoftFaqStore::poll() {
    if (!pending_ || !pending_->done.load(std::memory_order_acquire)) return false;
    auto task = std::move(pending_);
    if (!task->response.isObject()) {
        lastStatus_ = "offline";
        return false;
    }
    if (task->response["notModified"].asBool()) {
        lastStatus_ = "synced";
        return false;
    }
    const std::string etag = task->response["etag"].str();
    if (applyServerPayload(task->response, etag)) {
        return true;
    }
    lastStatus_ = "offline";
    return false;
}

std::vector<ResolvedFaqEntry> LoftFaqStore::resolvedEntries(ui::Language lang) const {
    const std::string want = ui::languageCode(lang);
    std::vector<ResolvedFaqEntry> out;
    out.reserve(entries_.size());
    for (const auto& e : entries_) {
        const FaqTranslation* tr = findTranslation(e, want);
        if (!tr) tr = findTranslation(e, "en");
        if (!tr) tr = findTranslation(e, "pt-BR");
        if (!tr && !e.translations.empty()) tr = &e.translations.begin()->second;
        if (!tr) continue;
        out.push_back({e.slug, e.category, tr->question, tr->answer});
    }
    return out;
}

} // namespace xc::loft
