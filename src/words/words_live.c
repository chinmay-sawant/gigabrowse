#include "tables.h"

const WordRow words_live[] = {
    {{"Entry dismissed", "प्रविष्टि हटाई गई", "Entrada descartada", "Eintrag geschlossen",
      "Entrée écartée", "Entrada dispensada", "項目を閉じました", "استُبعد المدخل"}},
    {{"%d entries dismissed", "%d प्रविष्टियाँ हटाई गईं", "%d entradas descartadas",
      "%d Einträge geschlossen", "%d entrées écartées", "%d entradas dispensadas",
      "%d件の項目を閉じました", "المداخل المستبعدة: %d"}},
    {{"Open in Preview", "पूर्वावलोकन में खोलें", "Abrir en vista previa", "In Vorschau öffnen",
      "Ouvrir dans l’aperçu", "Abrir na prévia", "プレビューで開く", "فتح في المعاينة"}},
    {{"Keep as Pinned Tab", "पिन किए टैब के रूप में रखें", "Conservar como pestaña fijada",
      "Als angehefteten Tab behalten", "Garder comme onglet épinglé", "Manter como aba fixada",
      "固定タブとして残す", "الإبقاء كعلامة تبويب مثبتة"}},
    {{"Kept as a pinned tab below the folder", "फ़ोल्डर के नीचे पिन किए टैब के रूप में रखा गया",
      "Conservada como pestaña fijada debajo de la carpeta",
      "Als angehefteter Tab unter dem Ordner behalten",
      "Gardé comme onglet épinglé sous le dossier", "Mantida como aba fixada abaixo da pasta",
      "フォルダの下に固定タブとして残しました", "أُبقيت كعلامة تبويب مثبتة أسفل المجلد"}},
    {{"Refresh Now", "अभी ताज़ा करें", "Actualizar ahora", "Jetzt aktualisieren",
      "Actualiser maintenant", "Atualizar agora", "今すぐ更新", "التحديث الآن"}},
    {{"Mark All as Read", "सभी को पढ़ा हुआ करें", "Marcar todo como leído",
      "Alle als gelesen markieren", "Tout marquer comme lu", "Marcar tudo como lido",
      "すべて既読にする", "وضع علامة مقروء على الكل"}},
    {{"Dismiss Opened Entries", "खोली गई प्रविष्टियाँ हटाएँ", "Descartar entradas abiertas",
      "Geöffnete Einträge schließen", "Écarter les entrées ouvertes", "Dispensar entradas abertas",
      "開いた項目を閉じる", "استبعاد المداخل المفتوحة"}},
    {{"Live Folder Settings", "लाइव फ़ोल्डर सेटिंग", "Ajustes de la carpeta en vivo",
      "Einstellungen des Live-Ordners", "Réglages du dossier dynamique", "Ajustes da pasta ao vivo",
      "ライブフォルダの設定", "إعدادات المجلد الحي"}},
    {{"What is open on screen stays", "जो स्क्रीन पर खुला है वह बना रहता है",
      "Lo que está abierto en pantalla se queda", "Was auf dem Bildschirm offen ist, bleibt",
      "Ce qui est ouvert à l’écran reste", "O que está aberto na tela fica",
      "画面に開いているものは残ります", "يبقى ما هو مفتوح على الشاشة"}},
    {{"The site has asked to be left alone until %s", "साइट ने तब तक न पूछने को कहा है: %s",
      "El sitio ha pedido que no se le consulte hasta %s",
      "Die Website möchte bis %s nicht gefragt werden",
      "Le site a demandé à ne pas être sollicité avant %s",
      "O site pediu para não ser consultado até %s", "サイトの要請により%sまで問い合わせません",
      "طلب الموقع عدم سؤاله حتى %s"}},
    {{", new", ", नया", ", nueva", ", neu", ", nouveau", ", nova", "、新規", "، جديد"}},
    {{", live", ", लाइव", ", en vivo", ", live", ", dynamique", ", ao vivo", "、ライブ", "، حي"}},
    {{", %d new", ", %d नए", ", %d nuevas", ", %d neu", ", %d nouveaux", ", %d novas", "、新規%d件",
      "، الجديدة: %d"}},
    {{"%d new", "%d नए", "%d nuevas", "%d neu", "%d nouveaux", "%d novas", "新規%d件", "%d جديدة"}},
    {{", could not be refreshed", ", ताज़ा नहीं हो सका", ", no se pudo actualizar",
      ", konnte nicht aktualisiert werden", ", n’a pas pu être actualisé",
      ", não foi possível atualizar", "、更新できませんでした", "، تعذر التحديث"}},
    {{"Not refreshed", "ताज़ा नहीं हुआ", "Sin actualizar", "Nicht aktualisiert", "Non actualisé",
      "Não atualizada", "未更新", "لم يُحدَّث"}},
    {{"The folder %s follows this already.", "फ़ोल्डर %s इसे पहले से फ़ॉलो करता है।",
      "La carpeta %s ya sigue esto.", "Der Ordner %s folgt dem schon.",
      "Le dossier %s suit déjà ceci.", "A pasta %s já segue isto.",
      "フォルダ%sがすでにフォローしています。", "المجلد %s يتابع هذا بالفعل."}},
    {{"There is no room for another live folder.", "और लाइव फ़ोल्डर की जगह नहीं है।",
      "No hay sitio para otra carpeta en vivo.", "Für einen weiteren Live-Ordner ist kein Platz.",
      "Il n’y a plus de place pour un dossier dynamique.", "Não há lugar para outra pasta ao vivo.",
      "ライブフォルダはこれ以上作れません。", "لا متسع لمجلد حي آخر."}},
    {{"The folder %s is in the sidebar.", "फ़ोल्डर %s साइडबार में है।",
      "La carpeta %s está en la barra lateral.", "Der Ordner %s ist in der Seitenleiste.",
      "Le dossier %s est dans la barre latérale.", "A pasta %s está na barra lateral.",
      "フォルダ%sはサイドバーにあります。", "المجلد %s في الشريط الجانبي."}},
    {{"%s is an ordinary folder now. Nothing in it was closed.",
      "%s अब सामान्य फ़ोल्डर है। इसमें कुछ बंद नहीं किया गया।",
      "%s es ahora una carpeta normal. No se cerró nada en ella.",
      "%s ist jetzt ein gewöhnlicher Ordner. Nichts darin wurde geschlossen.",
      "%s est maintenant un dossier ordinaire. Rien n’y a été fermé.",
      "%s agora é uma pasta comum. Nada nela foi fechado.",
      "%sは通常のフォルダになりました。中のものは閉じられていません。",
      "%s مجلد عادي الآن. لم يُغلق شيء فيه."}},
    {{"today at ", "आज ", "hoy a las ", "heute um ", "aujourd’hui à ", "hoje às ", "今日 ",
      "اليوم عند "}},
    {{"only when you say so", "केवल आपके कहने पर", "solo cuando lo pidas", "nur wenn Sie es sagen",
      "seulement à votre demande", "só quando você pedir", "指示したときだけ", "فقط عندما تطلب"}},
    {{"every hour", "हर घंटे", "cada hora", "stündlich", "toutes les heures", "a cada hora",
      "1時間ごと", "كل ساعة"}},
    {{"Asks %.*s", "%.*s से पूछता है", "Consulta %.*s", "Fragt %.*s", "Interroge %.*s",
      "Consulta %.*s", "問い合わせ先: %.*s", "يسأل %.*s"}},
    {{", which passes on to %s,", ", जो %s को आगे भेजता है,", ", que remite a %s,",
      ", das an %s weiterleitet,", ", qui renvoie vers %s,", ", que encaminha para %s,",
      " (転送先: %s)、", "، الذي يحيل إلى %s،"}},
    {{" while the browser is open", ", जब तक ब्राउज़र खुला है", " mientras el navegador está abierto",
      ", solange der Browser offen ist", " tant que le navigateur est ouvert",
      " enquanto o navegador está aberto", " (ブラウザを開いている間)", " ما دام المتصفح مفتوحًا"}},
    {{" Last answer ", " पिछला उत्तर: ", " Última respuesta: ", " Letzte Antwort: ",
      " Dernière réponse : ", " Última resposta: ", " 最後の応答: ", " آخر رد: "}},
    {{" It is being asked now.", " अभी पूछा जा रहा है।", " Se está consultando ahora.",
      " Wird gerade gefragt.", " Interrogation en cours.", " Está sendo consultado agora.",
      " 現在問い合わせ中です。", " يُسأل الآن."}},
    {{" Next request about ", " अगला अनुरोध लगभग: ", " Próxima consulta: ",
      " Nächste Anfrage etwa: ", " Prochaine requête vers : ", " Próxima consulta: ",
      " 次の問い合わせ予定: ", " الطلب التالي نحو: "}},
    {{"The site did not answer the last time.", "साइट ने पिछली बार उत्तर नहीं दिया।",
      "El sitio no respondió la última vez.", "Die Website hat beim letzten Mal nicht geantwortet.",
      "Le site n’a pas répondu la dernière fois.", "O site não respondeu da última vez.",
      "前回、サイトは応答しませんでした。", "لم يرد الموقع في المرة الأخيرة."}},
    {{"GitHub shows no such project or search to those who are not signed in.",
      "GitHub साइन इन न किए लोगों को ऐसा कोई प्रोजेक्ट या खोज नहीं दिखाता।",
      "GitHub no muestra ese proyecto o búsqueda a quien no ha iniciado sesión.",
      "GitHub zeigt Nichtangemeldeten kein solches Projekt und keine solche Suche.",
      "GitHub ne montre pas ce projet ou cette recherche aux personnes non connectées.",
      "O GitHub não mostra esse projeto ou busca a quem não está conectado.",
      "GitHubはサインインしていない人にこのプロジェクトや検索を表示しません。",
      "لا يعرض GitHub هذا المشروع أو البحث لغير المسجلين."}},
    {{"The site refused the last request (%d).", "साइट ने पिछला अनुरोध ठुकरा दिया (%d)।",
      "El sitio rechazó la última consulta (%d).",
      "Die Website hat die letzte Anfrage abgelehnt (%d).",
      "Le site a refusé la dernière requête (%d).", "O site recusou o último pedido (%d).",
      "サイトが前回の要求を拒否しました (%d)。", "رفض الموقع الطلب الأخير (%d)."}},
    {{"What is at this address is not a feed, and names none.",
      "इस पते पर कोई फ़ीड नहीं है, और न किसी फ़ीड का पता है।",
      "Lo que hay en esta dirección no es un canal ni indica ninguno.",
      "Unter dieser Adresse ist kein Feed, und es wird keiner genannt.",
      "Ce qui se trouve à cette adresse n’est pas un flux et n’en indique aucun.",
      "O que há neste endereço não é um feed, nem indica um.",
      "このアドレスにあるのはフィードではなく、フィードの案内もありません。",
      "ما في هذا العنوان ليس موجزًا ولا يشير إلى موجز."}},
    {{"The feed is larger than 2 MB and could not be read.", "फ़ीड 2 MB से बड़ी है और पढ़ी नहीं जा सकी।",
      "El canal supera los 2 MB y no se pudo leer.",
      "Der Feed ist größer als 2 MB und konnte nicht gelesen werden.",
      "Le flux dépasse 2 Mo et n’a pas pu être lu.", "O feed tem mais de 2 MB e não pôde ser lido.",
      "フィードが2 MBを超えているため読み取れませんでした。",
      "الموجز أكبر من 2 م.ب وتعذرت قراءته."}},
    {{"The site says that this feed has ended. It is not asked any more.",
      "साइट कहती है कि यह फ़ीड समाप्त हो गई। अब इससे नहीं पूछा जाता।",
      "El sitio dice que este canal ha terminado. Ya no se consulta.",
      "Die Website meldet, dass dieser Feed beendet ist. Er wird nicht mehr abgefragt.",
      "Le site indique que ce flux est terminé. Il n’est plus interrogé.",
      "O site diz que este feed acabou. Ele não é mais consultado.",
      "サイトによるとこのフィードは終了しました。今後は問い合わせません。",
      "يقول الموقع إن هذا الموجز انتهى. لم يعد يُسأل."}},
    {{"The address leads into the local network, where a site has no business to send you.",
      "यह पता स्थानीय नेटवर्क में ले जाता है, जहाँ किसी साइट को आपको भेजने का कोई काम नहीं।",
      "La dirección lleva a la red local, adonde un sitio no tiene por qué enviarte.",
      "Die Adresse führt ins lokale Netzwerk, wohin eine Website Sie nicht zu schicken hat.",
      "L’adresse mène au réseau local, où un site n’a pas à vous envoyer.",
      "O endereço leva à rede local, para onde um site não deveria enviar você.",
      "このアドレスはローカルネットワークを指しています。サイトが誘導すべき場所ではありません。",
      "يؤدي العنوان إلى الشبكة المحلية، ولا شأن لموقع بإرسالك إليها."}},
    {{"The site asks to be left alone until ", "साइट तब तक न पूछने को कहती है: ",
      "El sitio pide que no se le consulte hasta ", "Die Website möchte nicht gefragt werden bis ",
      "Le site demande à ne pas être sollicité avant ", "O site pede para não ser consultado até ",
      "次の時刻まで問い合わせないようサイトが求めています: ", "يطلب الموقع عدم سؤاله حتى "}},
    {{"By Hand", "ख़ुद", "A mano", "Von Hand", "À la main", "Manualmente", "手動", "يدويًا"}},
    {{"Every Day", "हर दिन", "Cada día", "Täglich", "Chaque jour", "Todo dia", "毎日", "كل يوم"}},
    {{" in ", ", यहाँ: ", " en ", " in ", " dans ", " em ", "、場所: ", " في "}},
    {{"Newest %d", "सबसे नए %d", "Los %d más nuevos", "Neueste %d", "%d plus récents",
      "%d mais novos", "新しい%d件", "أحدث %d"}},
    {{"Stop Following", "फ़ॉलो करना बंद करें", "Dejar de seguir", "Nicht mehr folgen", "Ne plus suivre",
      "Parar de seguir", "フォローをやめる", "إيقاف المتابعة"}},
    {{"On the page you came from", "जिस पेज से आप आए, उस पर", "En la página de la que vienes",
      "Auf der Seite, von der Sie kommen", "Sur la page d’où vous venez",
      "Na página de onde você veio", "直前のページで見つかったもの", "في الصفحة التي أتيت منها"}},
    {{"What do you want to follow?", "आप क्या फ़ॉलो करना चाहते हैं?", "¿Qué quieres seguir?",
      "Wem möchten Sie folgen?", "Que voulez-vous suivre ?", "O que você quer seguir?",
      "何をフォローしますか？", "ماذا تريد أن تتابع؟"}},
    {{"%.*s names no feed on this page. If you know the address of one, type it below.",
      "%.*s इस पेज पर कोई फ़ीड नहीं बताता। अगर आप किसी का पता जानते हैं, तो नीचे लिखें।",
      "%.*s no indica ningún canal en esta página. Si conoces la dirección de uno, escríbela "
      "abajo.",
      "%.*s nennt auf dieser Seite keinen Feed. Wenn Sie die Adresse eines Feeds kennen, geben Sie "
      "sie unten ein.",
      "%.*s n’indique aucun flux sur cette page. Si vous en connaissez l’adresse, tapez-la "
      "ci-dessous.",
      "%.*s não indica nenhum feed nesta página. Se você sabe o endereço de um, digite-o abaixo.",
      "%.*"
      "sのこのページにはフィードの案内がありません。アドレスがわかる場合は下に入力してください。",
      "لا يشير %.*s إلى أي موجز في هذه الصفحة. إن كنت تعرف عنوان موجز فاكتبه أدناه."}},
    {{"Asks %.*s now, and then once a day unless you choose otherwise.",
      "अभी %.*s से पूछता है, फिर दिन में एक बार, जब तक आप कुछ और न चुनें।",
      "Consulta %.*s ahora, y luego una vez al día salvo que elijas otra cosa.",
      "Fragt %.*s jetzt und dann einmal am Tag, wenn Sie nichts anderes wählen.",
      "Interroge %.*s maintenant, puis une fois par jour sauf autre choix.",
      "Consulta %.*s agora, e depois uma vez por dia, a menos que você escolha outra coisa.",
      "%.*sに今すぐ、その後は変更しない限り1日1回問い合わせます。",
      "يسأل %.*s الآن، ثم مرة في اليوم ما لم تختر غير ذلك."}},
    {{"In the sidebar", "साइडबार में", "En la barra lateral", "In der Seitenleiste",
      "Dans la barre latérale", "Na barra lateral", "サイドバーにあります", "في الشريط الجانبي"}},
    {{"Follow", "फ़ॉलो करें", "Seguir", "Folgen", "Suivre", "Seguir", "フォロー", "متابعة"}},
    {{"Follow an address", "कोई पता फ़ॉलो करें", "Seguir una dirección", "Einer Adresse folgen",
      "Suivre une adresse", "Seguir um endereço", "アドレスをフォロー", "متابعة عنوان"}},
    {{"Address of a feed or a site, or a project on GitHub",
      "फ़ीड या साइट का पता, या GitHub का प्रोजेक्ट",
      "Dirección de un canal o sitio, o un proyecto de GitHub",
      "Adresse eines Feeds oder einer Website oder ein Projekt auf GitHub",
      "Adresse d’un flux ou d’un site, ou projet sur GitHub",
      "Endereço de um feed ou site, ou um projeto no GitHub",
      "フィードやサイトのアドレス、またはGitHubのプロジェクト",
      "عنوان موجز أو موقع، أو مشروع على GitHub"}},
    {{"example.org/feed.xml, or owner/project on GitHub",
      "example.org/feed.xml, या GitHub पर owner/project",
      "example.org/feed.xml, u owner/project en GitHub",
      "example.org/feed.xml oder owner/project auf GitHub",
      "example.org/feed.xml, ou owner/project sur GitHub",
      "example.org/feed.xml, ou owner/project no GitHub",
      "example.org/feed.xml、またはGitHubの owner/project",
      "example.org/feed.xml، أو owner/project على GitHub"}},
    {{"What a site learns", "साइट को क्या पता चलता है", "Qué averigua un sitio",
      "Was eine Website erfährt", "Ce qu’un site apprend", "O que um site fica sabendo",
      "サイトに伝わること", "ما الذي يعرفه الموقع"}},
    {{"A request is the address of the feed and nothing about you: no cookies, no page that you "
      "come from, no number that stands for you. The site sees your network address, as with every "
      "page. If it gives its answer a mark, the browser returns that for a week at most, so that "
      "the site can say that nothing is new. Clearing the history forgets it.",
      "अनुरोध में केवल फ़ीड का पता होता है, आपके बारे में कुछ नहीं: न कुकी, न पिछला पेज, न आपकी पहचान का कोई "
      "नंबर। साइट को आपका नेटवर्क पता दिखता है, जैसा हर पेज पर होता है। अगर वह अपने उत्तर पर कोई चिह्न लगाए, "
      "तो ब्राउज़र उसे ज़्यादा से ज़्यादा एक सप्ताह तक लौटाता है, ताकि साइट बता सके कि कुछ नया नहीं है। इतिहास "
      "मिटाने पर वह भुला दिया जाता है।",
      "La consulta es la dirección del canal y nada sobre ti: sin cookies, sin la página de la que "
      "vienes, sin un número que te represente. El sitio ve tu dirección de red, como con "
      "cualquier página. Si marca su respuesta, el navegador devuelve la marca durante una semana "
      "como máximo, para que el sitio pueda decir que no hay nada nuevo. Borrar el historial la "
      "olvida.",
      "Eine Anfrage enthält die Adresse des Feeds und nichts über Sie: keine Cookies, keine "
      "vorherige Seite, keine Nummer, die für Sie steht. Die Website sieht Ihre Netzwerkadresse, "
      "wie bei jeder Seite. Versieht sie ihre Antwort mit einer Marke, gibt der Browser diese "
      "höchstens eine Woche lang zurück, damit die Website sagen kann, dass es nichts Neues gibt. "
      "Das Löschen des Verlaufs vergisst sie.",
      "Une requête contient l’adresse du flux et rien sur vous : pas de cookies, pas de page "
      "d’origine, pas de numéro qui vous représente. Le site voit votre adresse réseau, comme pour "
      "toute page. S’il marque sa réponse, le navigateur renvoie cette marque pendant une semaine "
      "au plus, pour que le site puisse dire qu’il n’y a rien de neuf. Effacer l’historique "
      "l’oublie.",
      "Um pedido contém o endereço do feed e nada sobre você: sem cookies, sem a página de origem, "
      "sem número que o represente. O site vê seu endereço de rede, como em qualquer página. Se "
      "ele marcar a resposta, o navegador devolve a marca por no máximo uma semana, para o site "
      "poder dizer que não há nada novo. Limpar o histórico a esquece.",
      "要求に含まれるのはフィードのアドレスだけで、あなたの情報は含まれません。Cookieも、参照元のペ"
      "ージも、あなたを表す番号もありません。ほかのページと同様、ネットワークアドレスはサイトに見え"
      "ます。サイトが応答に印を付けた場合、新着がないと伝えられるよう、ブラウザは最長1週間それを返"
      "します。履歴を消去すると忘れます。",
      "يحوي الطلب عنوان الموجز ولا شيء عنك: لا ملفات تعريف ارتباط ولا الصفحة التي أتيت منها ولا "
      "رقم يدل عليك. يرى الموقع عنوان شبكتك كما في كل صفحة. إذا وضع علامة على رده فالمتصفح يعيدها "
      "لأسبوع على الأكثر ليتمكن الموقع من القول إنه لا جديد. مسح السجل ينساها."}},
    {{"Nothing is asked while the browser is closed or the tabs are along the top, nor by itself "
      "while the computer saves power, is online through a phone or saves data. A site that does "
      "not answer is asked less and less often. The entries themselves, their pictures included, "
      "are fetched when you open them, and not before.",
      "ब्राउज़र बंद होने या टैब ऊपर होने पर कुछ नहीं पूछा जाता, और न अपने आप तब जब कंप्यूटर बिजली या डेटा बचा "
      "रहा हो या फ़ोन से ऑनलाइन हो। जो साइट उत्तर नहीं देती उससे कम-कम पूछा जाता है। प्रविष्टियाँ और उनकी "
      "तस्वीरें तभी लाई जाती हैं जब आप उन्हें खोलें, पहले नहीं।",
      "No se consulta nada con el navegador cerrado o con las pestañas arriba, ni por sí solo "
      "mientras el ordenador ahorra energía o datos o se conecta por un teléfono. A un sitio que "
      "no responde se le consulta cada vez menos. Las entradas, con sus imágenes, se cargan cuando "
      "las abres, no antes.",
      "Es wird nichts abgefragt, wenn der Browser geschlossen ist oder die Tabs oben sind, und "
      "nicht von selbst, wenn der Computer Strom oder Daten spart oder über ein Telefon online "
      "ist. Eine Website, die nicht antwortet, wird immer seltener gefragt. Die Einträge selbst "
      "samt Bildern werden erst beim Öffnen geladen.",
      "Rien n’est demandé quand le navigateur est fermé ou que les onglets sont en haut, ni de "
      "lui-même quand l’ordinateur économise l’énergie ou les données ou passe par un téléphone. "
      "Un site qui ne répond pas est interrogé de moins en moins. Les entrées, images comprises, "
      "sont chargées quand vous les ouvrez, pas avant.",
      "Nada é consultado com o navegador fechado ou as abas no topo, nem sozinho quando o "
      "computador economiza energia ou dados ou está conectado por um telefone. Um site que não "
      "responde é consultado cada vez menos. As entradas, com suas imagens, são carregadas quando "
      "você as abre, não antes.",
      "ブラウザを閉じているときやタブが上部にあるときは問い合わせません。省電力中、電話経由の接続中"
      "、データ節約中も自動では問い合わせません。応答しないサイトへの問い合わせは次第に減ります。項"
      "目の内容や画像は、開いたときに初めて取得します。",
      "لا يُسأل شيء والمتصفح مغلق أو علامات التبويب في الأعلى، ولا تلقائيًا حين يوفر الحاسوب الطاقة "
      "أو البيانات أو يتصل عبر هاتف. الموقع الذي لا يرد يُسأل أقل فأقل. لا تُجلب المداخل نفسها "
      "وصورها إلا عند فتحها."}},
    {{"An entry that you have opened stays until you dismiss it. The others leave when they are "
      "not among the newest any more.",
      "जो प्रविष्टि आपने खोली है वह हटाने तक रहती है। बाक़ी तब चली जाती हैं जब वे सबसे नई में नहीं रहतीं।",
      "Una entrada que has abierto se queda hasta que la descartes. Las demás se van cuando ya no "
      "están entre las más nuevas.",
      "Ein geöffneter Eintrag bleibt, bis Sie ihn schließen. Die anderen verschwinden, wenn sie "
      "nicht mehr zu den neuesten gehören.",
      "Une entrée ouverte reste jusqu’à ce que vous l’écartiez. Les autres partent quand elles ne "
      "sont plus parmi les plus récentes.",
      "Uma entrada que você abriu fica até ser dispensada. As outras saem quando não estão mais "
      "entre as mais novas.",
      "開いた項目は閉じるまで残ります。それ以外は新しい項目から外れると消えます。",
      "يبقى المدخل الذي فتحته حتى تستبعده. تغادر البقية حين لا تعود من الأحدث."}},
    {{"A live folder in the sidebar fills itself with what is new on a site: the entries of its "
      "feed, or the issues and pull requests of a project on GitHub. They are tabs that load when "
      "you open them.",
      "साइडबार का लाइव फ़ोल्डर साइट की नई चीज़ों से ख़ुद भरता है: उसकी फ़ीड की प्रविष्टियाँ, या GitHub प्रोजेक्ट "
      "के issues और pull requests। ये टैब हैं जो खोलने पर लोड होते हैं।",
      "Una carpeta en vivo de la barra lateral se llena sola con lo nuevo de un sitio: las "
      "entradas de su canal, o los issues y pull requests de un proyecto de GitHub. Son pestañas "
      "que se cargan al abrirlas.",
      "Ein Live-Ordner in der Seitenleiste füllt sich von selbst mit Neuem von einer Website: den "
      "Einträgen ihres Feeds oder den Issues und Pull Requests eines Projekts auf GitHub. Es sind "
      "Tabs, die beim Öffnen laden.",
      "Un dossier dynamique de la barre latérale se remplit tout seul avec les nouveautés d’un "
      "site : les entrées de son flux, ou les issues et pull requests d’un projet GitHub. Ce sont "
      "des onglets chargés à l’ouverture.",
      "Uma pasta ao vivo na barra lateral se enche sozinha com as novidades de um site: as "
      "entradas do feed, ou as issues e pull requests de um projeto no GitHub. São abas que "
      "carregam quando você as abre.",
      "サイドバーのライブフォルダには、サイトの新着が自動で入ります。フィードの項目や、GitHubプロジ"
      "ェクトのIssueやPull Requestです。開いたときに読み込まれるタブです。",
      "يمتلئ المجلد الحي في الشريط الجانبي تلقائيًا بجديد الموقع: مداخل موجزه، أو المسائل وطلبات "
      "السحب لمشروع على GitHub. إنها علامات تبويب تُحمّل عند فتحها."}},
    {{"Your tabs are along the top, where there are no folders.",
      "आपके टैब ऊपर हैं, जहाँ फ़ोल्डर नहीं होते।", "Tus pestañas están arriba, donde no hay carpetas.",
      "Ihre Tabs sind oben, wo es keine Ordner gibt.",
      "Vos onglets sont en haut, où il n’y a pas de dossiers.",
      "Suas abas estão no topo, onde não há pastas.",
      "タブが上部にあるため、フォルダは使えません。", "علامات تبويبك في الأعلى حيث لا مجلدات."}},
    {{"Open Settings", "सेटिंग खोलें", "Abrir ajustes", "Einstellungen öffnen", "Ouvrir les réglages",
      "Abrir ajustes", "設定を開く", "فتح الإعدادات"}},
    {{"Your live folders", "आपके लाइव फ़ोल्डर", "Tus carpetas en vivo", "Ihre Live-Ordner",
      "Vos dossiers dynamiques", "Suas pastas ao vivo", "ライブフォルダ一覧", "مجلداتك الحية"}},
    {{"Live Folder", "लाइव फ़ोल्डर", "Carpeta en vivo", "Live-Ordner", "Dossier dynamique",
      "Pasta ao vivo", "ライブフォルダ", "مجلد حي"}},
    {{"This list is about you, and GitHub only shows it to those who sign in. A live folder never "
      "does.",
      "यह सूची आपके बारे में है, और GitHub इसे केवल साइन इन करने वालों को दिखाता है। लाइव फ़ोल्डर कभी साइन इन "
      "नहीं करता।",
      "Esta lista trata de ti, y GitHub solo la muestra a quien inicia sesión. Una carpeta en vivo "
      "nunca lo hace.",
      "Diese Liste betrifft Sie, und GitHub zeigt sie nur Angemeldeten. Ein Live-Ordner meldet "
      "sich nie an.",
      "Cette liste vous concerne, et GitHub ne la montre qu’aux personnes connectées. Un dossier "
      "dynamique ne se connecte jamais.",
      "Esta lista é sobre você, e o GitHub só a mostra a quem entra. Uma pasta ao vivo nunca "
      "entra.",
      "これはあなたに関するリストで、GitHubはサインインした人にのみ表示します。ライブフォルダはサイ"
      "ンインしません。",
      "هذه القائمة عنك، ولا يعرضها GitHub إلا للمسجلين. المجلد الحي لا يسجل الدخول أبدًا."}},
    {{"Type an address.", "कोई पता लिखें।", "Escribe una dirección.", "Geben Sie eine Adresse ein.",
      "Tapez une adresse.", "Digite um endereço.", "アドレスを入力してください。", "اكتب عنوانًا."}},
    {{"This is not an address of the web.", "यह वेब का पता नहीं है।", "Esto no es una dirección web.",
      "Das ist keine Webadresse.", "Ce n’est pas une adresse web.",
      "Isto não é um endereço da web.", "ウェブのアドレスではありません。", "هذا ليس عنوان ويب."}},
    {{"Loading", "लोड हो रहा है", "Cargando", "Wird geladen", "Chargement", "Carregando",
      "読み込み中", "جارٍ التحميل"}},
};
const size_t words_live_count = ARRAY_LEN(words_live);
