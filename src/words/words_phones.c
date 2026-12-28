#include "tables.h"

const WordRow words_phones[] = {
    {{"Connect a Phone", "फ़ोन जोड़ें", "Conectar un teléfono", "Telefon verbinden",
      "Connecter un téléphone", "Conectar um celular", "スマートフォンを接続", "توصيل هاتف"}},
    {{"Send Page to Phone", "पेज फ़ोन पर भेजें", "Enviar página al teléfono", "Seite ans Telefon senden",
      "Envoyer la page au téléphone", "Enviar página ao celular", "ページをスマートフォンに送る",
      "إرسال الصفحة إلى الهاتف"}},
    {{"Pages and codes from your phone", "आपके फ़ोन से पेज और कोड", "Páginas y códigos de tu teléfono",
      "Seiten und Codes von Ihrem Telefon", "Pages et codes de votre téléphone",
      "Páginas e códigos do seu celular", "スマートフォンからのページとコード",
      "صفحات ورموز من هاتفك"}},
    {{"Files are not accepted. One was sent by ", "फ़ाइलें नहीं ली जातीं। एक फ़ाइल इसने भेजी: ",
      "No se aceptan archivos. Uno lo envió ", "Dateien werden nicht angenommen. Eine kam von ",
      "Les fichiers ne sont pas acceptés. Envoyé par ",
      "Arquivos não são aceitos. Um foi enviado por ",
      "ファイルは受け取りません。送信元: ", "لا تُقبل الملفات. أرسل أحدها "}},
    {{"The text is too long. It was sent by ", "टेक्स्ट बहुत लंबा है। भेजने वाला: ",
      "El texto es demasiado largo. Lo envió ", "Der Text ist zu lang. Er kam von ",
      "Le texte est trop long. Envoyé par ", "O texto é longo demais. Foi enviado por ",
      "テキストが長すぎます。送信元: ", "النص طويل جدًا. أرسله "}},
    {{"Text with a link from ", "लिंक वाला टेक्स्ट, भेजने वाला: ", "Texto con un enlace de ",
      "Text mit einem Link von ", "Texte avec un lien de ", "Texto com um link de ",
      "リンク付きテキスト、送信元: ", "نص فيه رابط من "}},
    {{"Page from ", "पेज, भेजने वाला: ", "Página de ", "Seite von ", "Page de ", "Página de ",
      "ページ、送信元: ", "صفحة من "}},
    {{"Text from ", "टेक्स्ट, भेजने वाला: ", "Texto de ", "Text von ", "Texte de ", "Texto de ",
      "テキスト、送信元: ", "نص من "}},
    {{"Code copied", "कोड कॉपी हुआ", "Código copiado", "Code kopiert", "Code copié",
      "Código copiado", "コードをコピーしました", "نُسخ الرمز"}},
    {{"The code was not copied", "कोड कॉपी नहीं हुआ", "El código no se copió",
      "Der Code wurde nicht kopiert", "Le code n’a pas été copié", "O código não foi copiado",
      "コードをコピーできませんでした", "لم يُنسخ الرمز"}},
    {{"No phone is here now. Open KDE Connect on it",
      "अभी कोई फ़ोन पास नहीं है। उस पर KDE Connect खोलें",
      "No hay ningún teléfono ahora. Abre KDE Connect en él",
      "Kein Telefon ist gerade da. Öffnen Sie dort KDE Connect",
      "Aucun téléphone n’est là. Ouvrez-y KDE Connect",
      "Nenhum celular está aqui agora. Abra o KDE Connect nele",
      "接続中のスマートフォンがありません。KDE Connect を開いてください",
      "لا يوجد هاتف متصل الآن. افتح KDE Connect عليه"}},
    {{"Page sent to ", "पेज भेजा गया: ", "Página enviada a ", "Seite gesendet an ", "Page envoyée à ",
      "Página enviada para ", "ページを送信しました: ", "أُرسلت الصفحة إلى "}},
    {{"Fill the code from ", "कोड भरें, भेजने वाला: ", "Rellenar el código de ", "Code einsetzen von ",
      "Remplir le code de ", "Preencher o código de ",
      "コードを入力、送信元: ", "تعبئة الرمز من "}},
    {{"The phone is connected, but the system did not store that.",
      "फ़ोन जुड़ गया है, लेकिन सिस्टम ने इसे सहेजा नहीं।",
      "El teléfono está conectado, pero el sistema no lo guardó.",
      "Das Telefon ist verbunden, aber das System hat das nicht gespeichert.",
      "Le téléphone est connecté, mais le système ne l’a pas enregistré.",
      "O celular está conectado, mas o sistema não guardou isso.",
      "接続しましたが、システムに保存できませんでした。", "الهاتف متصل، لكن النظام لم يحفظ ذلك."}},
    {{"The phone said no.", "फ़ोन ने मना कर दिया।", "El teléfono dijo que no.",
      "Das Telefon hat abgelehnt.", "Le téléphone a refusé.", "O celular recusou.",
      "スマートフォン側で拒否されました。", "رفض الهاتف."}},
    {{"A device asks to be connected. If it is yours, choose Connect next to its name here.",
      "एक उपकरण जुड़ना चाहता है। अगर वह आपका है, तो यहाँ उसके नाम के पास “जोड़ें” चुनें।",
      "Un dispositivo pide conectarse. Si es tuyo, elige Conectar junto a su nombre aquí.",
      "Ein Gerät möchte verbunden werden. Ist es Ihres, wählen Sie hier neben seinem Namen "
      "„Verbinden“.",
      "Un appareil demande à être connecté. S’il est à vous, choisissez Connecter ici, à côté de "
      "son nom.",
      "Um aparelho pede para se conectar. Se for seu, escolha Conectar ao lado do nome dele aqui.",
      "機器が接続を求めています。自分のものなら、ここでその名前の横の「接続」を選んでください。",
      "يطلب جهاز التوصيل. إن كان جهازك فاختر «توصيل» بجانب اسمه هنا."}},
    {{"Communication with phones failed several times. It is off until the browser starts again.",
      "फ़ोन से संपर्क कई बार विफल हुआ। ब्राउज़र के दोबारा शुरू होने तक यह बंद है।",
      "La comunicación con teléfonos falló varias veces. Queda apagada hasta que el navegador se "
      "reinicie.",
      "Die Verbindung mit Telefonen ist mehrmals gescheitert. Sie ist aus, bis der Browser neu "
      "startet.",
      "La communication avec les téléphones a échoué plusieurs fois. Elle est coupée jusqu’au "
      "redémarrage du navigateur.",
      "A comunicação com celulares falhou várias vezes. Fica desligada até o navegador reiniciar.",
      "スマートフォンとの通信に何度も失敗しました。ブラウザを再起動するまでオフになります。",
      "فشل التواصل مع الهواتف عدة مرات. سيبقى متوقفًا حتى يُعاد تشغيل المتصفح."}},
    {{"The phone is no longer reachable. Try it again.", "फ़ोन चला गया। फिर कोशिश करें।",
      "El teléfono se ha ido. Inténtalo de nuevo.",
      "Das Telefon ist weg. Versuchen Sie es noch einmal.", "Le téléphone est parti. Réessayez.",
      "O celular saiu. Tente de novo.",
      "スマートフォンとの接続が切れました。もう一度試してください。",
      "انقطع الهاتف. حاول مرة أخرى."}},
    {{"No free port was found to listen at.", "सुनने के लिए कोई खाली पोर्ट नहीं मिला।",
      "No se encontró ningún puerto libre.", "Es wurde kein freier Port gefunden.",
      "Aucun port libre n’a été trouvé.", "Nenhuma porta livre foi encontrada.",
      "待ち受けに使える空きポートがありません。", "لم يُعثر على منفذ خالٍ."}},
    {{"The system did not return what was stored about your phones.",
      "आपके फ़ोन के बारे में सहेजी जानकारी सिस्टम नहीं दे रहा।",
      "El sistema no entrega lo guardado sobre tus teléfonos.",
      "Das System gibt nicht heraus, was über Ihre Telefone gespeichert ist.",
      "Le système ne donne pas ce qui est enregistré sur vos téléphones.",
      "O sistema não entrega o que foi guardado sobre seus celulares.",
      "保存したスマートフォンの情報をシステムから読み出せません。",
      "لا يتيح النظام ما حُفظ عن هواتفك."}},
    {{"The system did not store the key, so nothing was switched on.",
      "सिस्टम ने कुंजी नहीं सहेजी, इसलिए कुछ भी चालू नहीं हुआ।",
      "El sistema no guardó la clave, así que no se activó nada.",
      "Das System hat den Schlüssel nicht gespeichert, darum wurde nichts eingeschaltet.",
      "Le système n’a pas enregistré la clé, rien n’a donc été activé.",
      "O sistema não guardou a chave, por isso nada foi ligado.",
      "鍵を保存できなかったため、オンにしませんでした。", "لم يحفظ النظام المفتاح، فلم يُشغَّل شيء."}},
    {{"Nothing was connected. If the characters were not the same, somebody else may be in this "
      "network.",
      "कुछ नहीं जोड़ा गया। अगर अक्षर एक जैसे नहीं थे, तो इस नेटवर्क में कोई और हो सकता है।",
      "No se conectó nada. Si los caracteres no eran iguales, puede haber alguien más en esta red.",
      "Es wurde nichts verbunden. Waren die Zeichen nicht gleich, ist vielleicht noch jemand in "
      "diesem Netz.",
      "Rien n’a été connecté. Si les caractères différaient, quelqu’un d’autre est peut-être sur "
      "ce réseau.",
      "Nada foi conectado. Se os caracteres não eram iguais, pode haver mais alguém nesta rede.",
      "接続しませんでした。文字が違っていた場合、このネットワークに他の誰かがいるかもしれません。",
      "لم يُوصَّل شيء. إن لم تتطابق الرموز فقد يكون شخص آخر في هذه الشبكة."}},
    {{"It took too long. Try it again.", "बहुत देर हो गई। फिर कोशिश करें।",
      "Tardó demasiado. Inténtalo de nuevo.",
      "Es hat zu lange gedauert. Versuchen Sie es noch einmal.",
      "Cela a pris trop de temps. Réessayez.", "Demorou demais. Tente de novo.",
      "時間切れです。もう一度試してください。", "استغرق الأمر وقتًا طويلًا. حاول مرة أخرى."}},
    {{"Pages, texts and one-time codes from your phone, and pages to it, straight through your own "
      "network. There is no account and no server.",
      "आपके फ़ोन से पेज, टेक्स्ट और वन-टाइम कोड, और फ़ोन पर पेज, सीधे आपके अपने नेटवर्क से। न कोई खाता, न कोई "
      "सर्वर।",
      "Páginas, textos y códigos de un solo uso de tu teléfono, y páginas hacia él, directamente "
      "por tu propia red. No hay cuenta ni servidor.",
      "Seiten, Texte und Einmalcodes von Ihrem Telefon und Seiten dorthin, direkt durch Ihr "
      "eigenes Netz. Es gibt kein Konto und keinen Server.",
      "Pages, textes et codes à usage unique de votre téléphone, et pages vers lui, directement "
      "par votre propre réseau. Il n’y a ni compte ni serveur.",
      "Páginas, textos e códigos de uso único do seu celular, e páginas para ele, direto pela sua "
      "própria rede. Não há conta nem servidor.",
      "スマートフォンからページ、テキスト、ワンタイムコードを受け取り、ページを送ります。自分のネッ"
      "トワークの中だけを通り、アカウントもサーバーもありません。",
      "صفحات ونصوص ورموز لمرة واحدة من هاتفك، وصفحات إليه، مباشرة عبر شبكتك. لا حساب ولا خادم."}},
    {{"What you need", "आपको क्या चाहिए", "Qué necesitas", "Was Sie brauchen", "Ce qu’il vous faut",
      "O que você precisa", "必要なもの", "ما تحتاج إليه"}},
    {{"Install the free KDE Connect app on the phone, from the app store for Android or iPhone. "
      "Both devices must be in your own network.",
      "फ़ोन पर मुफ़्त ऐप KDE Connect, उसके स्टोर से, Android या iPhone के लिए, और दोनों उपकरण आपके अपने नेटवर्क "
      "में।",
      "La app gratuita KDE Connect en el teléfono, de su tienda, para Android o iPhone, y ambos "
      "dispositivos en tu propia red.",
      "Die kostenlose App KDE Connect auf dem Telefon, aus dessen Store, für Android oder iPhone, "
      "und beide Geräte in Ihrem eigenen Netz.",
      "L’app gratuite KDE Connect sur le téléphone, depuis sa boutique, pour Android ou iPhone, et "
      "les deux appareils sur votre propre réseau.",
      "O app gratuito KDE Connect no celular, da loja dele, para Android ou iPhone, e os dois "
      "dispositivos na sua própria rede.",
      "スマートフォンに無料アプリ KDE Connect（Android または "
      "iPhone、各ストアから）を入れ、両方の機器を自分のネットワークにつなぎます。",
      "تطبيق KDE Connect المجاني على الهاتف من متجره، لأندرويد أو آيفون، والجهازان في شبكتك."}},
    {{"What happens when it is on", "चालू होने पर क्या होता है", "Qué ocurre cuando está activado",
      "Was geschieht, wenn es an ist", "Ce qui se passe quand c’est activé",
      "O que acontece quando está ligado", "オンのときの動作", "ما يحدث عند التشغيل"}},
    {{"In networks that you call your own, and in no others, this computer says its name and "
      "listens for phones that you have connected. Before a phone is connected, you compare "
      "characters on both screens.",
      "जिन नेटवर्क को आप अपना कहते हैं, सिर्फ़ उन्हीं में यह कंप्यूटर अपना नाम बताता है और आपके जोड़े फ़ोन सुनता है। "
      "फ़ोन जुड़ने से पहले आप दोनों स्क्रीन पर अक्षर मिलाते हैं।",
      "En las redes que llamas tuyas, y en ninguna otra, este ordenador dice su nombre y escucha a "
      "los teléfonos que has conectado. Antes de conectar un teléfono, comparas los caracteres en "
      "ambas pantallas.",
      "In Netzen, die Sie Ihre eigenen nennen, und in keinen anderen, nennt dieser Computer seinen "
      "Namen und hört auf Telefone, die Sie verbunden haben. Bevor ein Telefon verbunden wird, "
      "vergleichen Sie die Zeichen auf beiden Bildschirmen.",
      "Sur les réseaux que vous dites vôtres, et sur aucun autre, cet ordinateur donne son nom et "
      "écoute les téléphones que vous avez connectés. Avant de connecter un téléphone, vous "
      "comparez les caractères sur les deux écrans.",
      "Nas redes que você chama de suas, e em nenhuma outra, este computador diz o nome dele e "
      "escuta os celulares que você conectou. Antes de conectar um celular, você compara os "
      "caracteres nas duas telas.",
      "自分のものと指定したネットワークでだけ、このコンピュータは名前を知らせ、接続済みのスマートフ"
      "ォンを待ちます。接続の前に、両方の画面で文字を見比べます。",
      "في الشبكات التي تعدّها شبكاتك، لا في غيرها، يعلن هذا الحاسوب اسمه ويستمع للهواتف التي "
      "وصّلتها. وقبل توصيل هاتف تقارن الرموز على الشاشتين."}},
    {{"macOS will ask whether this browser may find devices in your local network. That is for "
      "this.",
      "macOS पूछेगा कि क्या यह ब्राउज़र आपके स्थानीय नेटवर्क में उपकरण ढूँढ सकता है। वह इसी के लिए है।",
      "macOS preguntará si este navegador puede encontrar dispositivos en tu red local. Es para "
      "esto.",
      "macOS wird fragen, ob dieser Browser Geräte in Ihrem lokalen Netzwerk finden darf. Das ist "
      "dafür.",
      "macOS demandera si ce navigateur peut trouver des appareils sur votre réseau local. C’est "
      "pour cela.",
      "O macOS vai perguntar se este navegador pode encontrar dispositivos na sua rede local. É "
      "para isto.",
      "このブラウザがローカルネットワーク上のデバイスを探してよいか、macOS "
      "が尋ねます。この機能のためです。",
      "سيسأل macOS هل يجوز لهذا المتصفح العثور على أجهزة في شبكتك المحلية. ذلك من أجل هذه "
      "الميزة."}},
    {{"The name that phones see", "फ़ोन को दिखने वाला नाम", "El nombre que ven los teléfonos",
      "Der Name, den Telefone sehen", "Le nom que voient les téléphones",
      "O nome que os celulares veem", "スマートフォンに表示される名前", "الاسم الذي تراه الهواتف"}},
    {{"Name of this computer for phones", "फ़ोन के लिए इस कंप्यूटर का नाम",
      "Nombre de este ordenador para los teléfonos", "Name dieses Computers für Telefone",
      "Nom de cet ordinateur pour les téléphones", "Nome deste computador para celulares",
      "スマートフォンに見せるこのコンピュータの名前", "اسم هذا الحاسوب لدى الهواتف"}},
    {{"My Computer", "मेरा कंप्यूटर", "Mi ordenador", "Mein Computer", "Mon ordinateur",
      "Meu computador", "マイコンピュータ", "حاسوبي"}},
    {{"No local network", "कोई स्थानीय नेटवर्क नहीं", "Sin red local", "Kein lokales Netz",
      "Aucun réseau local", "Sem rede local", "ローカルネットワークなし", "لا توجد شبكة محلية"}},
    {{"This computer is not in one now, or is in one that cannot be told apart from others. "
      "Nothing is sent or received.",
      "यह कंप्यूटर अभी किसी में नहीं है, या ऐसे में है जिसे दूसरों से अलग नहीं पहचाना जा सकता। न कुछ बताया जाता है, "
      "न सुना जाता है।",
      "Este ordenador no está en ninguna ahora, o en una que no se distingue de otras. No se dice "
      "ni se escucha nada.",
      "Dieser Computer ist gerade in keinem oder in einem, das sich nicht von anderen "
      "unterscheiden lässt. Es wird nichts gesagt und nichts gehört.",
      "Cet ordinateur n’est sur aucun réseau, ou sur un réseau impossible à distinguer d’autres. "
      "Rien n’est dit ni écouté.",
      "Este computador não está em nenhuma agora, ou está em uma que não se distingue das outras. "
      "Nada é dito e nada é ouvido.",
      "今はどのネットワークにもいないか、他と区別できないネットワークにいます。何も送らず、何も受け"
      "取りません。",
      "هذا الحاسوب ليس في شبكة الآن، أو في شبكة لا تُميَّز عن غيرها. لا يُقال شيء ولا يُسمع شيء."}},
    {{"The network of the router %s", "राउटर %s का नेटवर्क", "La red del router %s",
      "Das Netz des Routers %s", "Le réseau du routeur %s", "A rede do roteador %s",
      "ルーター %s のネットワーク", "شبكة الموجّه %s"}},
    {{"Is this your own network, such as at home? Until you say so, nothing is sent or received "
      "in it.",
      "क्या यह आपका अपना है, जैसे घर का? जब तक आप हाँ न कहें, इसमें न कुछ बताया जाता है, न सुना जाता है।",
      "¿Es tuya, por ejemplo la de casa? Hasta que lo digas, en ella no se dice ni se escucha "
      "nada.",
      "Ist es Ihr eigenes, zum Beispiel zu Hause? Bis Sie das sagen, wird darin nichts gesagt und "
      "nichts gehört.",
      "Est-ce le vôtre, chez vous par exemple ? Tant que vous ne le dites pas, rien n’y est dit ni "
      "écouté.",
      "É sua, em casa por exemplo? Até você dizer que sim, nada é dito e nada é ouvido nela.",
      "自宅など、自分のネットワークですか？ そう指定するまで、何も送らず、何も受け取りません。",
      "هل هي شبكتك، في المنزل مثلًا؟ إلى أن تقول ذلك لا يُقال فيها شيء ولا يُسمع شيء."}},
    {{"One of yours. This computer listens at %d.%d.%d.%d, port %d.",
      "आपका अपना। यह कंप्यूटर %d.%d.%d.%d, पोर्ट %d पर सुनता है।",
      "Una de las tuyas. Este ordenador escucha en %d.%d.%d.%d, puerto %d.",
      "Eines von Ihren. Dieser Computer hört auf %d.%d.%d.%d, Port %d.",
      "L’un des vôtres. Cet ordinateur écoute sur %d.%d.%d.%d, port %d.",
      "Uma das suas. Este computador escuta em %d.%d.%d.%d, porta %d.",
      "自分のネットワークです。このコンピュータは %d.%d.%d.%d、ポート %d で待っています。",
      "إحدى شبكاتك. يستمع هذا الحاسوب على %d.%d.%d.%d، المنفذ %d."}},
    {{"One of yours.", "आपका अपना।", "Una de las tuyas.", "Eines von Ihren.", "L’un des vôtres.",
      "Uma das suas.", "自分のネットワークです。", "إحدى شبكاتك."}},
    {{"Not Mine", "मेरा नहीं", "No es mía", "Nicht meines", "Pas le mien", "Não é minha",
      "自分のものではない", "ليست شبكتي"}},
    {{"This Is My Network", "यह मेरा नेटवर्क है", "Es mi red", "Das ist mein Netz", "C’est mon réseau",
      "Esta é minha rede", "自分のネットワーク", "هذه شبكتي"}},
    {{"Your phones", "आपके फ़ोन", "Tus teléfonos", "Ihre Telefone", "Vos téléphones",
      "Seus celulares", "接続済みのスマートフォン", "هواتفك"}},
    {{"It cannot send anything here any more until you connect it again.",
      "जब तक आप इसे फिर से न जोड़ें, यह यहाँ कुछ नहीं भेज सकता।",
      "Ya no podrá enviar nada aquí hasta que lo conectes de nuevo.",
      "Es kann hierher nichts mehr senden, bis Sie es neu verbinden.",
      "Il ne pourra plus rien envoyer ici tant que vous ne le reconnectez pas.",
      "Ele não poderá enviar mais nada para cá até você conectá-lo de novo.",
      "もう一度接続するまで、ここへ何も送れなくなります。",
      "لن يستطيع إرسال شيء إلى هنا حتى توصّله من جديد."}},
    {{"Here now", "अभी यहाँ है", "Aquí ahora", "Gerade da", "Présent", "Aqui agora", "接続中",
      "موجود الآن"}},
    {{"Not here now. Open KDE Connect on it, in the same network.",
      "अभी यहाँ नहीं है। उसी नेटवर्क में उस पर KDE Connect खोलें।",
      "No está aquí ahora. Abre KDE Connect en él, en la misma red.",
      "Gerade nicht da. Öffnen Sie dort KDE Connect, im selben Netz.",
      "Absent. Ouvrez-y KDE Connect, sur le même réseau.",
      "Não está aqui agora. Abra o KDE Connect nele, na mesma rede.",
      "今は接続していません。同じネットワークで KDE Connect を開いてください。",
      "ليس هنا الآن. افتح KDE Connect عليه في الشبكة نفسها."}},
    {{"Does the phone show the same?", "क्या फ़ोन पर भी यही दिख रहा है?",
      "¿Muestra el teléfono lo mismo?", "Zeigt das Telefon dasselbe?",
      "Le téléphone affiche-t-il la même chose ?", "O celular mostra o mesmo?",
      "スマートフォンにも同じ文字が出ていますか？", "هل يعرض الهاتف الرموز نفسها؟"}},
    {{"Now accept it on the phone, if the same characters are there.",
      "अगर वहाँ भी वही अक्षर हैं, तो अब फ़ोन पर स्वीकार करें।",
      "Ahora acéptalo en el teléfono, si están los mismos caracteres.",
      "Nehmen Sie es jetzt auf dem Telefon an, wenn dort dieselben Zeichen stehen.",
      "Acceptez maintenant sur le téléphone, si les mêmes caractères y sont.",
      "Agora aceite no celular, se os mesmos caracteres estiverem lá.",
      "同じ文字が出ていれば、スマートフォン側で承認してください。",
      "اقبل الآن على الهاتف إن كانت الرموز نفسها هناك."}},
    {{"Compare all eight characters. If one differs, somebody else is between the two devices.",
      "आठों अक्षर मिलाएँ। एक भी अलग हो, तो दोनों उपकरणों के बीच कोई और है।",
      "Compara los ocho caracteres. Si uno difiere, hay alguien entre los dos dispositivos.",
      "Vergleichen Sie alle acht Zeichen. Ist eines anders, steht jemand zwischen den beiden "
      "Geräten.",
      "Comparez les huit caractères. Si l’un diffère, quelqu’un se trouve entre les deux "
      "appareils.",
      "Compare os oito caracteres. Se um for diferente, há alguém entre os dois dispositivos.",
      "8文字すべてを見比べてください。1つでも違えば、2台の間に他の誰かがいます。",
      "قارن الرموز الثمانية كلها. إن اختلف أحدها فهناك شخص آخر بين الجهازين."}},
    {{"Yes, the Same", "हाँ, वही", "Sí, lo mismo", "Ja, dasselbe", "Oui, la même", "Sim, o mesmo",
      "はい、同じです", "نعم، نفسها"}},
    {{"Look for a phone in this network", "इस नेटवर्क में फ़ोन ढूँढें", "Buscar un teléfono en esta red",
      "Ein Telefon in diesem Netz suchen", "Chercher un téléphone sur ce réseau",
      "Procurar um celular nesta rede", "このネットワークでスマートフォンを探す",
      "البحث عن هاتف في هذه الشبكة"}},
    {{"For three minutes other devices can find this computer.",
      "तीन मिनट तक दूसरे उपकरण इस कंप्यूटर को ढूँढ सकते हैं।",
      "Durante tres minutos otros dispositivos pueden encontrar este ordenador.",
      "Drei Minuten lang können andere Geräte diesen Computer finden.",
      "Pendant trois minutes, d’autres appareils peuvent trouver cet ordinateur.",
      "Por três minutos outros dispositivos podem encontrar este computador.",
      "3分間、他の機器からこのコンピュータが見つけられます。",
      "لثلاث دقائق تستطيع الأجهزة الأخرى العثور على هذا الحاسوب."}},
    {{"Look for a Phone", "फ़ोन ढूँढें", "Buscar un teléfono", "Telefon suchen", "Chercher un téléphone",
      "Procurar um celular", "スマートフォンを探す", "البحث عن هاتف"}},
    {{"Looking\xE2\x80\xA6", "ढूँढ रहे हैं…", "Buscando…", "Suche läuft…", "Recherche…", "Procurando…",
      "探しています…", "جارٍ البحث…"}},
    {{"Open KDE Connect on the phone and keep it open. Then choose Connect here.",
      "फ़ोन पर KDE Connect खोलें और खुला रखें। फिर यहाँ “जोड़ें” चुनें।",
      "Abre KDE Connect en el teléfono y déjalo abierto. Luego elige Conectar aquí.",
      "Öffnen Sie KDE Connect auf dem Telefon und lassen Sie es offen. Wählen Sie dann hier "
      "„Verbinden“.",
      "Ouvrez KDE Connect sur le téléphone et laissez-le ouvert. Choisissez ensuite Connecter ici.",
      "Abra o KDE Connect no celular e deixe aberto. Depois escolha Conectar aqui.",
      "スマートフォンで KDE Connect を開いたままにして、ここで「接続」を選んでください。",
      "افتح KDE Connect على الهاتف وأبقه مفتوحًا. ثم اختر «توصيل» هنا."}},
    {{"Sent in the last minutes", "पिछले कुछ मिनटों में भेजा गया", "Enviado en los últimos minutos",
      "In den letzten Minuten gesendet", "Envoyé ces dernières minutes",
      "Enviado nos últimos minutos", "数分以内に届いたもの", "أُرسل في الدقائق الأخيرة"}},
    {{"Forget", "भूल जाएँ", "Olvidar", "Vergessen", "Oublier", "Esquecer", "消去", "نسيان"}},
    {{"This computer", "यह कंप्यूटर", "Este ordenador", "Dieser Computer", "Cet ordinateur",
      "Este computador", "このコンピュータ", "هذا الحاسوب"}},
    {{"What phones call it", "फ़ोन इसे इस नाम से जानते हैं", "Cómo lo llaman los teléfonos",
      "So nennen ihn Telefone", "Son nom pour les téléphones", "Como os celulares o chamam",
      "スマートフォンでの表示名", "اسمه لدى الهواتف"}},
    {{"Turn it off", "इसे बंद करें", "Desactivarlo", "Ausschalten", "Le désactiver", "Desligar",
      "オフにする", "إيقافه"}},
    {{"Nothing is sent or received. Your phones and networks are kept for the next time.",
      "न कुछ बताया जाता है, न सुना जाता है। आपके फ़ोन और नेटवर्क अगली बार के लिए रखे जाते हैं।",
      "No se dice ni se escucha nada. Tus teléfonos y redes se guardan para la próxima vez.",
      "Es wird nichts gesagt und nichts gehört. Ihre Telefone und Netze bleiben für das nächste "
      "Mal erhalten.",
      "Rien n’est dit ni écouté. Vos téléphones et réseaux sont gardés pour la prochaine fois.",
      "Nada é dito e nada é ouvido. Seus celulares e redes ficam guardados para a próxima vez.",
      "何も送らず、何も受け取りません。スマートフォンとネットワークは次回のために残ります。",
      "لا يُقال شيء ولا يُسمع شيء. تبقى هواتفك وشبكاتك للمرة القادمة."}},
    {{"Forget everything", "सब कुछ भूल जाएँ", "Olvidar todo", "Alles vergessen", "Tout oublier",
      "Esquecer tudo", "すべて消去", "نسيان كل شيء"}},
    {{"Turns it off, and removes the phones, the networks and the key of this computer.",
      "इसे बंद करता है और फ़ोन, नेटवर्क और इस कंप्यूटर की कुंजी हटा देता है।",
      "Lo desactiva y elimina los teléfonos, las redes y la clave de este ordenador.",
      "Schaltet es aus und entfernt die Telefone, die Netze und den Schlüssel dieses Computers.",
      "Le désactive et supprime les téléphones, les réseaux et la clé de cet ordinateur.",
      "Desliga e remove os celulares, as redes e a chave deste computador.",
      "オフにして、スマートフォン、ネットワーク、このコンピュータの鍵を削除します。",
      "يوقفه ويزيل الهواتف والشبكات ومفتاح هذا الحاسوب."}},
    {{"Accepted from a phone: pages, texts, the clipboard when you send it, and out of "
      "notifications "
      "only a one-time code or a link, for two minutes and never written down. Not accepted: "
      "files, commands, remote control, contacts and SMS. An iPhone sends only while its app is "
      "open, and "
      "no notifications.",
      "फ़ोन से लिया जाता है: पेज, टेक्स्ट, क्लिपबोर्ड जब आप भेजें, और सूचनाओं में से सिर्फ़ वन-टाइम कोड या लिंक, दो "
      "मिनट के लिए और कभी लिखकर नहीं। नहीं लिया जाता: फ़ाइलें, कमांड, रिमोट कंट्रोल, संपर्क और SMS। iPhone "
      "सिर्फ़ तब भेजता है जब उसका ऐप खुला हो, और सूचनाएँ नहीं भेजता।",
      "Se acepta de un teléfono: páginas, textos, el portapapeles cuando lo envías, y de las "
      "notificaciones solo un código de un solo uso o un enlace, durante dos minutos y sin "
      "escribirlo nunca. No se acepta: archivos, órdenes, control remoto, contactos ni SMS. Un "
      "iPhone solo envía mientras su app está abierta, y ninguna notificación.",
      "Von einem Telefon angenommen: Seiten, Texte, die Zwischenablage, wenn Sie sie senden, und "
      "aus Mitteilungen nur ein Einmalcode oder ein Link, für zwei Minuten und nie aufgeschrieben. "
      "Nicht angenommen: Dateien, Befehle, Fernsteuerung, Kontakte und SMS. Ein iPhone sendet nur, "
      "solange seine App offen ist, und keine Mitteilungen.",
      "Accepté d’un téléphone : pages, textes, le presse-papiers quand vous l’envoyez, et des "
      "notifications seulement un code à usage unique ou un lien, pendant deux minutes et jamais "
      "écrit. Refusé : fichiers, commandes, contrôle à distance, contacts et SMS. Un iPhone "
      "n’envoie que si son app est ouverte, et aucune notification.",
      "Aceito de um celular: páginas, textos, a área de transferência quando você a envia, e das "
      "notificações só um código de uso único ou um link, por dois minutos e nunca gravado. Não "
      "aceito: arquivos, comandos, controle remoto, contatos e SMS. Um iPhone só envia enquanto o "
      "app está aberto, e nenhuma notificação.",
      "受け取るもの: "
      "ページ、テキスト、送ったときのクリップボード、通知の中のワンタイムコードかリンクだけ（2分間"
      "、保存しません）。受け取らないもの: ファイル、コマンド、リモート操作、連絡先、SMS。iPhone "
      "はアプリを開いている間だけ送信でき、通知は送りません。",
      "يُقبل من الهاتف: الصفحات والنصوص والحافظة عندما ترسلها، ومن الإشعارات رمز لمرة واحدة أو رابط "
      "فقط، لدقيقتين ودون كتابته أبدًا. لا يُقبل: الملفات والأوامر والتحكم عن بُعد وجهات الاتصال "
      "والرسائل القصيرة. يرسل آيفون فقط أثناء فتح تطبيقه، ولا يرسل إشعارات."}},
    {{"Turn On", "चालू करें", "Activar", "Einschalten", "Activer", "Ligar", "オンにする", "تشغيل"}},
    {{"Turn Off", "बंद करें", "Desactivar", "Ausschalten", "Désactiver", "Desligar", "オフにする",
      "إيقاف"}},
    {{"Connect", "जोड़ें", "Conectar", "Verbinden", "Connecter", "Conectar", "接続", "توصيل"}},
    {{"Computer", "कंप्यूटर", "Ordenador", "Computer", "Ordinateur", "Computador", "コンピュータ",
      "حاسوب"}},
    {{"Connect a Computer", "कंप्यूटर जोड़ें", "Conectar un ordenador", "Computer verbinden",
      "Connecter un ordinateur", "Conectar um computador", "コンピュータを接続", "توصيل حاسوب"}},
    {{"Send to Computer", "कंप्यूटर पर भेजें", "Enviar al ordenador", "An Computer senden",
      "Envoyer à l’ordinateur", "Enviar ao computador", "コンピュータに送る", "إرسال إلى الحاسوب"}},
    {{"No computer is here now", "अभी यहाँ कोई कंप्यूटर नहीं है", "Ahora no hay ningún ordenador aquí",
      "Gerade ist kein Computer da", "Aucun ordinateur n’est là",
      "Nenhum computador está aqui agora", "今、近くにコンピュータがありません",
      "لا يوجد حاسوب هنا الآن"}},
    {{"Pages to your computer and from it, straight through your own network. There is no account "
      "and no server.",
      "पेज आपके कंप्यूटर पर और वहाँ से, सीधे आपके अपने नेटवर्क से। न कोई खाता है, न कोई सर्वर।",
      "Páginas a tu ordenador y desde él, directamente por tu propia red. No hay cuenta ni "
      "servidor.",
      "Seiten an Ihren Computer und von ihm, direkt über Ihr eigenes Netz. Es gibt kein Konto und "
      "keinen Server.",
      "Des pages vers votre ordinateur et depuis lui, directement par votre propre réseau. Il n’y "
      "a ni compte ni serveur.",
      "Páginas para o seu computador e dele, direto pela sua própria rede. Não há conta nem "
      "servidor.",
      "ページをコンピュータと直接、自分のネットワークでやり取りします。アカウントもサーバーもありま"
      "せん。",
      "صفحات إلى حاسوبك ومنه، مباشرة عبر شبكتك الخاصة. لا حساب ولا خادم."}},
    {{"Install the free KDE Connect app on the computer. Both devices must be in your own network. "
      "Android "
      "does not say which network it is in, so you are asked about it each time.",
      "कंप्यूटर पर मुफ़्त ऐप KDE Connect, और दोनों डिवाइस आपके अपने नेटवर्क में। Android नहीं बताता कि वह किस "
      "नेटवर्क में है, इसलिए आपसे हर बार पूछा जाता है।",
      "En el ordenador, la aplicación gratuita KDE Connect, y ambos dispositivos en tu propia red. "
      "Android no dice en qué red está, así que se te pregunta cada vez.",
      "Auf dem Computer die kostenlose App KDE Connect, und beide Geräte in Ihrem eigenen Netz. "
      "Android sagt nicht, in welchem Netz es ist, darum werden Sie jedes Mal gefragt.",
      "Sur l’ordinateur, l’application gratuite KDE Connect, et les deux appareils dans votre "
      "propre réseau. Android ne dit pas dans quel réseau il est, la question est donc posée à "
      "chaque fois.",
      "No computador, o aplicativo gratuito KDE Connect, e os dois aparelhos na sua própria rede. "
      "O Android não diz em que rede está, por isso a pergunta é feita toda vez.",
      "コンピュータでは無料アプリ KDE "
      "Connect、そして両方の機器が自分のネットワークにあること。Android "
      "はどのネットワークにいるかを知らせないため、毎回確認します。",
      "على الحاسوب تطبيق KDE Connect المجاني، وكلا الجهازين في شبكتك الخاصة. لا يذكر Android "
      "الشبكة التي هو فيها، لذلك تُسأل عنها كل مرة."}},
    {{"Your computers", "आपके कंप्यूटर", "Tus ordenadores", "Ihre Computer", "Vos ordinateurs",
      "Seus computadores", "あなたのコンピュータ", "حواسيبك"}},
    {{"Not here now.", "अभी यहाँ नहीं है।", "Ahora no está aquí.", "Gerade nicht da.",
      "Absent pour le moment.", "Não está aqui agora.", "今は近くにありません。", "ليس هنا الآن."}},
    {{"Does the computer show the same?", "क्या कंप्यूटर वही दिखाता है?",
      "¿Muestra el ordenador lo mismo?", "Zeigt der Computer dasselbe?",
      "L’ordinateur affiche-t-il la même chose ?", "O computador mostra o mesmo?",
      "コンピュータにも同じ文字が表示されていますか?", "هل يعرض الحاسوب الشيء نفسه؟"}},
    {{"Now accept it on the computer, if the same characters are there.",
      "अगर वहाँ वही अक्षर हैं, तो अब कंप्यूटर पर स्वीकार करें।",
      "Acéptalo ahora en el ordenador si allí aparecen los mismos caracteres.",
      "Nehmen Sie es jetzt am Computer an, wenn dort dieselben Zeichen stehen.",
      "Acceptez maintenant sur l’ordinateur si les mêmes caractères y figurent.",
      "Aceite agora no computador se os mesmos caracteres estiverem lá.",
      "同じ文字が表示されていれば、コンピュータで承認してください。",
      "اقبل الآن على الحاسوب إذا ظهرت الأحرف نفسها هناك."}},
    {{"Look for a computer in this network", "इस नेटवर्क में कंप्यूटर खोजें",
      "Buscar un ordenador en esta red", "In diesem Netz nach einem Computer suchen",
      "Chercher un ordinateur dans ce réseau", "Procurar um computador nesta rede",
      "このネットワークでコンピュータを探す", "البحث عن حاسوب في هذه الشبكة"}},
    {{"For three minutes other devices can find this phone.",
      "तीन मिनट तक दूसरे डिवाइस इस फ़ोन को खोज सकते हैं।",
      "Durante tres minutos otros dispositivos pueden encontrar este teléfono.",
      "Drei Minuten lang können andere Geräte dieses Telefon finden.",
      "Pendant trois minutes, d’autres appareils peuvent trouver ce téléphone.",
      "Por três minutos, outros aparelhos podem encontrar este celular.",
      "3 分間、ほかの機器がこのスマートフォンを見つけられます。",
      "يمكن للأجهزة الأخرى العثور على هذا الهاتف لمدة ثلاث دقائق."}},
    {{"Look for a Computer", "कंप्यूटर खोजें", "Buscar un ordenador", "Computer suchen",
      "Chercher un ordinateur", "Procurar um computador", "コンピュータを探す", "البحث عن حاسوب"}},
    {{"Open KDE Connect on the computer. Then choose Connect here.",
      "कंप्यूटर पर KDE Connect खोलें। फिर यहाँ “जोड़ें” चुनें।",
      "Abre KDE Connect en el ordenador. Luego elige Conectar aquí.",
      "Öffnen Sie KDE Connect auf dem Computer. Wählen Sie dann hier „Verbinden“.",
      "Ouvrez KDE Connect sur l’ordinateur. Choisissez ensuite Connecter ici.",
      "Abra o KDE Connect no computador. Depois escolha Conectar aqui.",
      "コンピュータで KDE Connect を開き、ここで「接続」を選んでください。",
      "افتح KDE Connect على الحاسوب. ثم اختر «توصيل» هنا."}},
    {{"Connect only in a network where you trust everybody, never in a public one. The eight "
      "characters are what KDE Connect has, and they are too few: somebody in the network with a "
      "fast computer can be between the two devices and make both show the same.",
      "केवल ऐसे नेटवर्क में जोड़ें जहाँ आप सब पर भरोसा करते हैं, सार्वजनिक नेटवर्क में कभी नहीं। KDE Connect में आठ ही "
      "अक्षर हैं और वे कम हैं: नेटवर्क में तेज़ कंप्यूटर वाला कोई व्यक्ति दोनों उपकरणों के बीच आकर दोनों पर एक जैसे अक्षर "
      "दिखा सकता है।",
      "Conecta solo en una red donde confíes en todos, nunca en una pública. Los ocho caracteres "
      "son los que tiene KDE Connect y son muy pocos: alguien en la red con un ordenador rápido "
      "puede ponerse entre los dos dispositivos y hacer que ambos muestren lo mismo.",
      "Verbinden Sie nur in einem Netz, in dem Sie allen vertrauen, nie in einem öffentlichen. KDE "
      "Connect hat nur diese acht Zeichen, und das sind zu wenige: Jemand im Netz mit einem "
      "schnellen Computer kann zwischen den beiden Geräten stehen und beide dasselbe zeigen "
      "lassen.",
      "Connectez seulement dans un réseau où vous faites confiance à tous, jamais dans un réseau "
      "public. KDE Connect n’a que ces huit caractères, et c’est trop peu : quelqu’un du réseau "
      "avec un ordinateur rapide peut se placer entre les deux appareils et leur faire afficher la "
      "même chose.",
      "Conecte só em uma rede em que você confia em todos, nunca em uma pública. O KDE Connect tem "
      "só esses oito caracteres, e são poucos: alguém na rede com um computador rápido pode ficar "
      "entre os dois aparelhos e fazer ambos mostrarem o mesmo.",
      "全員を信頼できるネットワークでのみ接続し、公共のネットワークでは決して接続しないでください。"
      "KDE Connect "
      "の文字は八つだけで、十分ではありません。高速なコンピュータを持つ人がネットワーク内で二台の間"
      "に入り、両方に同じ文字を表示させることができます。",
      "وصّل فقط في شبكة تثق بكل من فيها، ولا توصّل أبدًا في شبكة عامة. ليس في KDE Connect إلا هذه "
      "الأحرف الثمانية وهي قليلة جدًا: يمكن لشخص في الشبكة لديه حاسوب سريع أن يقف بين الجهازين "
      "ويجعلهما يعرضان الشيء نفسه."}},
    {{"This phone", "यह फ़ोन", "Este teléfono", "Dieses Telefon", "Ce téléphone", "Este celular",
      "このスマートフォン", "هذا الهاتف"}},
    {{"What computers call it", "कंप्यूटर इसे क्या कहते हैं", "Cómo lo llaman los ordenadores",
      "Wie Computer es nennen", "Le nom que voient les ordinateurs",
      "Como os computadores o chamam", "コンピュータに表示される名前", "الاسم الذي تراه الحواسيب"}},
    {{"Name of this phone for computers", "कंप्यूटर के लिए इस फ़ोन का नाम",
      "Nombre de este teléfono para los ordenadores", "Name dieses Telefons für Computer",
      "Nom de ce téléphone pour les ordinateurs", "Nome deste celular para computadores",
      "コンピュータに見せるこのスマートフォンの名前", "اسم هذا الهاتف لدى الحواسيب"}},
    {{"In networks that you call your own, and in no others, this phone says its name and listens "
      "for computers that you have connected. Before a computer is connected, you compare "
      "characters on both screens.",
      "जिन नेटवर्क को आप अपना कहते हैं, सिर्फ़ उन्हीं में यह फ़ोन अपना नाम बताता है और आपके जोड़े कंप्यूटर सुनता है। "
      "कंप्यूटर जुड़ने से पहले आप दोनों स्क्रीन पर अक्षर मिलाते हैं।",
      "En las redes que llamas tuyas, y en ninguna otra, este teléfono dice su nombre y escucha a "
      "los ordenadores que has conectado. Antes de conectar un ordenador, comparas los caracteres "
      "en ambas pantallas.",
      "In Netzen, die Sie Ihre eigenen nennen, und in keinen anderen, nennt dieses Telefon seinen "
      "Namen und hört auf Computer, die Sie verbunden haben. Bevor ein Computer verbunden wird, "
      "vergleichen Sie die Zeichen auf beiden Bildschirmen.",
      "Sur les réseaux que vous dites vôtres, et sur aucun autre, ce téléphone donne son nom et "
      "écoute les ordinateurs que vous avez connectés. Avant de connecter un ordinateur, vous "
      "comparez les caractères sur les deux écrans.",
      "Nas redes que você chama de suas, e em nenhuma outra, este celular diz o nome dele e escuta "
      "os computadores que você conectou. Antes de conectar um computador, você compara os "
      "caracteres nas duas telas.",
      "自分のものと指定したネットワークでだけ、このスマートフォンは名前を知らせ、接続済みのコンピュ"
      "ータを待ちます。接続の前に、両方の画面で文字を見比べます。",
      "في الشبكات التي تعدّها شبكاتك، لا في غيرها، يعلن هذا الهاتف اسمه ويستمع للحواسيب التي "
      "وصّلتها. وقبل توصيل حاسوب تقارن الرموز على الشاشتين."}},
    {{"The name that computers see", "कंप्यूटर को दिखने वाला नाम", "El nombre que ven los ordenadores",
      "Der Name, den Computer sehen", "Le nom visible par les ordinateurs",
      "O nome que os computadores veem", "コンピュータに見える名前", "الاسم الظاهر للحواسيب"}},
    {{"My Phone", "मेरा फ़ोन", "Mi teléfono", "Mein Telefon", "Mon téléphone", "Meu celular",
      "マイスマートフォン", "هاتفي"}},
    {{"This phone is not in one now, or is in one that cannot be told apart from others. Nothing "
      "is sent or received.",
      "यह फ़ोन अभी किसी में नहीं है, या ऐसे में है जिसे दूसरों से अलग नहीं पहचाना जा सकता। न कुछ बताया जाता है, न "
      "सुना जाता है।",
      "Este teléfono no está en ninguna ahora, o en una que no se distingue de otras. No se dice "
      "ni se escucha nada.",
      "Dieses Telefon ist gerade in keinem oder in einem, das sich nicht von anderen unterscheiden "
      "lässt. Es wird nichts gesagt und nichts gehört.",
      "Ce téléphone n’est sur aucun réseau, ou sur un réseau impossible à distinguer d’autres. "
      "Rien n’est dit ni écouté.",
      "Este celular não está em nenhuma agora, ou está em uma que não se distingue das outras. "
      "Nada é dito e nada é ouvido.",
      "このスマートフォンは今どのネットワークにもいないか、他と区別できないネットワークにいます。何"
      "も送らず、何も受け取りません。",
      "هذا الهاتف ليس في شبكة الآن، أو في شبكة لا تُميَّز عن غيرها. لا يُقال شيء ولا يُسمع شيء."}},
    {{"One of yours. This phone listens at %d.%d.%d.%d, port %d.",
      "आपका अपना। यह फ़ोन %d.%d.%d.%d, पोर्ट %d पर सुनता है।",
      "Una de las tuyas. Este teléfono escucha en %d.%d.%d.%d, puerto %d.",
      "Eines von Ihren. Dieses Telefon hört auf %d.%d.%d.%d, Port %d.",
      "L’un des vôtres. Ce téléphone écoute sur %d.%d.%d.%d, port %d.",
      "Uma das suas. Este celular escuta em %d.%d.%d.%d, porta %d.",
      "自分のネットワークです。このスマートフォンは %d.%d.%d.%d、ポート %d で待っています。",
      "إحدى شبكاتك. يستمع هذا الهاتف على %d.%d.%d.%d، المنفذ %d."}},
    {{"Nothing is sent or received. Your computers are kept for the next time.",
      "न कुछ बताया जाता है, न सुना जाता है। आपके कंप्यूटर अगली बार के लिए रखे जाते हैं।",
      "No se dice ni se escucha nada. Tus ordenadores se guardan para la próxima vez.",
      "Es wird nichts gesagt und nichts gehört. Ihre Computer bleiben für das nächste Mal "
      "gespeichert.",
      "Rien n’est dit ni écouté. Vos ordinateurs sont conservés pour la prochaine fois.",
      "Nada é dito e nada é ouvido. Seus computadores ficam guardados para a próxima vez.",
      "何も送らず、何も受け取りません。コンピュータの情報は次回のために残ります。",
      "لا يُقال شيء ولا يُسمع شيء. تبقى حواسيبك محفوظة للمرة القادمة."}},
    {{"Turns it off, and removes the computers and the key of this phone.",
      "इसे बंद करता है और कंप्यूटर और इस फ़ोन की कुंजी हटा देता है।",
      "Lo desactiva y elimina los ordenadores y la clave de este teléfono.",
      "Schaltet es aus und entfernt die Computer und den Schlüssel dieses Telefons.",
      "Le désactive et supprime les ordinateurs et la clé de ce téléphone.",
      "Desliga e remove os computadores e a chave deste celular.",
      "オフにして、コンピュータとこのスマートフォンの鍵を削除します。",
      "يوقفه ويزيل الحواسيب ومفتاح هذا الهاتف."}},
    {{"Accepted from a computer: pages, texts, the clipboard when you send it, and out of "
      "notifications only a one-time code or a link, for two minutes and never written down. Not "
      "accepted: files, commands, remote control, contacts and SMS.",
      "कंप्यूटर से लिया जाता है: पेज, टेक्स्ट, क्लिपबोर्ड जब आप भेजें, और सूचनाओं में से सिर्फ़ वन-टाइम कोड या लिंक, दो "
      "मिनट के लिए और कभी लिखकर नहीं। नहीं लिया जाता: फ़ाइलें, कमांड, रिमोट कंट्रोल, संपर्क और SMS।",
      "Se acepta de un ordenador: páginas, textos, el portapapeles cuando lo envías, y de las "
      "notificaciones solo un código de un solo uso o un enlace, durante dos minutos y sin "
      "escribirlo nunca. No se acepta: archivos, órdenes, control remoto, contactos ni SMS.",
      "Von einem Computer angenommen: Seiten, Texte, die Zwischenablage, wenn Sie sie senden, und "
      "aus Mitteilungen nur ein Einmalcode oder ein Link, für zwei Minuten und nie aufgeschrieben. "
      "Nicht angenommen: Dateien, Befehle, Fernsteuerung, Kontakte und SMS.",
      "Accepté d’un ordinateur : pages, textes, le presse-papiers quand vous l’envoyez, et des "
      "notifications seulement un code à usage unique ou un lien, pendant deux minutes et jamais "
      "écrit. Refusé : fichiers, commandes, contrôle à distance, contacts et SMS.",
      "Aceito de um computador: páginas, textos, a área de transferência quando você a envia, e "
      "das notificações só um código de uso único ou um link, por dois minutos e nunca gravado. "
      "Não aceito: arquivos, comandos, controle remoto, contatos e SMS.",
      "コンピュータから受け取るもの: "
      "ページ、テキスト、送ったときのクリップボード、通知の中のワンタイムコードかリンクだけ（2分間"
      "、記録しません）。受け取らないもの: ファイル、コマンド、遠隔操作、連絡先、SMS。",
      "يُقبل من حاسوب: الصفحات والنصوص والحافظة عندما ترسلها، ومن الإشعارات رمز لمرة واحدة أو رابط "
      "فقط، لدقيقتين ولا يُكتب أبدًا. لا يُقبل: الملفات والأوامر والتحكم عن بُعد وجهات الاتصال "
      "والرسائل."}},
    {{"The computer is connected, but the system did not store that.",
      "कंप्यूटर जुड़ गया है, लेकिन सिस्टम ने इसे सहेजा नहीं।",
      "El ordenador está conectado, pero el sistema no lo guardó.",
      "Der Computer ist verbunden, aber das System hat das nicht gespeichert.",
      "L’ordinateur est connecté, mais le système ne l’a pas enregistré.",
      "O computador está conectado, mas o sistema não guardou isso.",
      "コンピュータに接続しましたが、システムに保存できませんでした。",
      "الحاسوب متصل، لكن النظام لم يحفظ ذلك."}},
    {{"The computer said no.", "कंप्यूटर ने मना कर दिया।", "El ordenador dijo que no.",
      "Der Computer hat abgelehnt.", "L’ordinateur a refusé.", "O computador recusou.",
      "コンピュータ側で拒否されました。", "رفض الحاسوب."}},
    {{"The clocks of the computer and of this phone differ too much.",
      "कंप्यूटर और इस फ़ोन की घड़ियों में बहुत अंतर है।",
      "Los relojes del ordenador y de este teléfono difieren demasiado.",
      "Die Uhren des Computers und dieses Telefons gehen zu weit auseinander.",
      "Les horloges de l’ordinateur et de ce téléphone diffèrent trop.",
      "Os relógios do computador e deste celular diferem demais.",
      "コンピュータとこのスマートフォンの時計の差が大きすぎます。",
      "ساعتا الحاسوب وهذا الهاتف مختلفتان كثيرًا."}},
    {{"Communication with computers failed several times. It is off until the browser starts "
      "again.",
      "कंप्यूटर से संपर्क कई बार विफल हुआ। ब्राउज़र के दोबारा शुरू होने तक यह बंद है।",
      "La comunicación con ordenadores falló varias veces. Queda apagada hasta que el navegador se "
      "reinicie.",
      "Die Verbindung mit Computern ist mehrmals gescheitert. Sie ist aus, bis der Browser neu "
      "startet.",
      "La communication avec les ordinateurs a échoué plusieurs fois. Elle est coupée jusqu’au "
      "redémarrage du navigateur.",
      "A comunicação com computadores falhou várias vezes. Fica desligada até o navegador "
      "reiniciar.",
      "コンピュータとの通信に何度も失敗しました。ブラウザを再起動するまでオフになります。",
      "فشل التواصل مع الحواسيب عدة مرات. سيبقى متوقفًا حتى يُعاد تشغيل المتصفح."}},
    {{"The computer is no longer reachable. Try it again.", "कंप्यूटर चला गया। फिर कोशिश करें।",
      "El ordenador se ha ido. Inténtalo de nuevo.",
      "Der Computer ist weg. Versuchen Sie es noch einmal.", "L’ordinateur est parti. Réessayez.",
      "O computador saiu. Tente de novo.",
      "コンピュータとの接続が切れました。もう一度試してください。",
      "انقطع الحاسوب. حاول مرة أخرى."}},
    {{"The system did not return what was stored about your computers.",
      "आपके कंप्यूटर के बारे में सहेजी जानकारी सिस्टम नहीं दे रहा।",
      "El sistema no entrega lo guardado sobre tus ordenadores.",
      "Das System gibt nicht heraus, was über Ihre Computer gespeichert ist.",
      "Le système ne donne pas ce qui est enregistré sur vos ordinateurs.",
      "O sistema não entrega o que foi guardado sobre seus computadores.",
      "保存したコンピュータの情報をシステムから読み出せません。",
      "لا يتيح النظام ما حُفظ عن حواسيبك."}},
    {{"Not connected yet. Only the weaker way of KDE Connect",
      "अभी जुड़ा नहीं है। सिर्फ़ KDE Connect का कमज़ोर तरीक़ा",
      "Aún no conectado. Solo la forma más débil de KDE Connect",
      "Noch nicht verbunden. Nur der schwächere Weg von KDE Connect",
      "Pas encore connecté. Seulement la méthode plus faible de KDE Connect",
      "Ainda não conectado. Só o modo mais fraco do KDE Connect",
      "まだ接続していません。KDE Connect の弱い方式のみ",
      "لم يُوصَّل بعد. طريقة KDE Connect الأضعف فقط"}},
    {{"GigaBrowse, not connected yet", "GigaBrowse, अभी जुड़ा नहीं है", "GigaBrowse, aún no conectado",
      "GigaBrowse, noch nicht verbunden", "GigaBrowse, pas encore connecté",
      "GigaBrowse, ainda não conectado", "GigaBrowse、まだ接続していません",
      "GigaBrowse، لم يُوصَّل بعد"}},
    {{"GigaBrowse on the other device works too, and makes comparing the characters much safer.",
      "दूसरे उपकरण पर GigaBrowse भी चलेगा, और तब अक्षर मिलाना कहीं ज़्यादा सुरक्षित है।",
      "También sirve GigaBrowse en el otro dispositivo, y entonces comparar los caracteres es "
      "mucho más seguro.",
      "GigaBrowse auf dem anderen Gerät geht ebenso, und dann ist das Vergleichen der Zeichen viel "
      "sicherer.",
      "GigaBrowse sur l’autre appareil convient aussi, et comparer les caractères est alors bien "
      "plus sûr.",
      "O GigaBrowse no outro aparelho também serve, e então comparar os caracteres é muito mais "
      "seguro.",
      "もう一方の機器で GigaBrowse "
      "を使うこともでき、その場合は文字の見比べがずっと安全になります。",
      "يصلح أيضًا GigaBrowse على الجهاز الآخر، وعندها تكون مقارنة الرموز أكثر أمانًا بكثير."}},
    {{"With GigaBrowse on the other device, open this page there too and look. Then choose Connect "
      "on one of the two.",
      "दूसरे उपकरण पर GigaBrowse हो, तो वहाँ भी यह पेज खोलें और खोज शुरू करें। फिर दोनों में से एक पर “जोड़ें” चुनें।",
      "Con GigaBrowse en el otro dispositivo, abre también allí esta página y busca. Luego elige "
      "Conectar en uno de los dos.",
      "Mit GigaBrowse auf dem anderen Gerät öffnen Sie diese Seite auch dort und suchen. Wählen "
      "Sie dann auf einem der beiden „Verbinden“.",
      "Avec GigaBrowse sur l’autre appareil, ouvrez aussi cette page là-bas et cherchez. "
      "Choisissez ensuite Connecter sur l’un des deux.",
      "Com o GigaBrowse no outro aparelho, abra esta página lá também e procure. Depois escolha "
      "Conectar em um dos dois.",
      "もう一方の機器でも GigaBrowse "
      "を使う場合は、そちらでもこのページを開いて探してください。その後、どちらか一方で「接続」を選"
      "びます。",
      "إن كان GigaBrowse على الجهاز الآخر فافتح هذه الصفحة هناك أيضًا وابحث. ثم اختر «توصيل» على "
      "أحد الجهازين."}},
    {{"Waiting for the other device. This page must be open there and looking.",
      "दूसरे उपकरण का इंतज़ार है। वहाँ यह पेज खुला होना चाहिए और खोज चालू होनी चाहिए।",
      "Esperando al otro dispositivo. Esta página debe estar abierta allí y buscando.",
      "Warten auf das andere Gerät. Dort muss diese Seite offen sein und suchen.",
      "En attente de l’autre appareil. Cette page doit y être ouverte et en recherche.",
      "Esperando o outro aparelho. Esta página precisa estar aberta lá e procurando.",
      "もう一方の機器を待っています。そちらでこのページを開き、探している状態にしてください。",
      "في انتظار الجهاز الآخر. يجب أن تكون هذه الصفحة مفتوحة هناك وتبحث."}},
    {{"Does the other device show the same?", "क्या दूसरे उपकरण पर भी यही दिख रहा है?",
      "¿Muestra el otro dispositivo lo mismo?", "Zeigt das andere Gerät dasselbe?",
      "L’autre appareil affiche-t-il la même chose ?", "O outro aparelho mostra o mesmo?",
      "もう一方の機器にも同じ文字が出ていますか？", "هل يعرض الجهاز الآخر الرموز نفسها؟"}},
    {{"Compare all six characters. If one differs, somebody else is between the two devices.",
      "छहों अक्षर मिलाएँ। एक भी अलग हो, तो दोनों उपकरणों के बीच कोई और है।",
      "Compara los seis caracteres. Si uno difiere, hay alguien entre los dos dispositivos.",
      "Vergleichen Sie alle sechs Zeichen. Ist eines anders, steht jemand zwischen den beiden "
      "Geräten.",
      "Comparez les six caractères. Si l’un diffère, quelqu’un se trouve entre les deux appareils.",
      "Compare os seis caracteres. Se um for diferente, há alguém entre os dois dispositivos.",
      "6文字すべてを見比べてください。1つでも違えば、2台の間に他の誰かがいます。",
      "قارن الرموز الستة كلها. إن اختلف أحدها فهناك شخص آخر بين الجهازين."}},
    {{"Now accept it on the other device, if the same characters are there.",
      "अगर वहाँ भी वही अक्षर हैं, तो अब दूसरे उपकरण पर स्वीकार करें।",
      "Ahora acéptalo en el otro dispositivo, si están los mismos caracteres.",
      "Nehmen Sie es jetzt auf dem anderen Gerät an, wenn dort dieselben Zeichen stehen.",
      "Acceptez maintenant sur l’autre appareil, si les mêmes caractères y sont.",
      "Agora aceite no outro aparelho, se os mesmos caracteres estiverem lá.",
      "同じ文字が出ていれば、もう一方の機器で承認してください。",
      "اقبل الآن على الجهاز الآخر إن كانت الرموز نفسها هناك."}},
    {{"The other device speaks as GigaBrowse. Somebody between the two would have to guess these "
      "characters, with a chance of one in a billion for each try.",
      "दूसरा उपकरण GigaBrowse के रूप में बात करता है। दोनों के बीच बैठे किसी को ये अक्षर अंदाज़े से बताने होंगे, हर "
      "कोशिश में एक अरब में एक मौक़ा।",
      "El otro dispositivo habla como GigaBrowse. Alguien entre los dos tendría que adivinar estos "
      "caracteres, con una probabilidad de una entre mil millones en cada intento.",
      "Das andere Gerät spricht als GigaBrowse. Jemand zwischen den beiden müsste diese Zeichen "
      "erraten, mit einer Chance von eins zu einer Milliarde bei jedem Versuch.",
      "L’autre appareil parle comme GigaBrowse. Quelqu’un entre les deux devrait deviner ces "
      "caractères, avec une chance sur un milliard à chaque essai.",
      "O outro aparelho fala como GigaBrowse. Alguém entre os dois teria de adivinhar estes "
      "caracteres, com uma chance em um bilhão a cada tentativa.",
      "もう一方の機器は GigaBrowse "
      "として通信しています。間に入った人はこの文字を言い当てるしかなく、当たる確率は1回につき10億"
      "分の1です。",
      "يتحدث الجهاز الآخر بصفته GigaBrowse. على من يقف بين الجهازين أن يخمّن هذه الرموز، باحتمال "
      "واحد من مليار في كل محاولة."}},
    {{"This device does not say that it is GigaBrowse, so this is the weaker way of KDE Connect. "
      "If GigaBrowse runs on it, do not connect: somebody may be between the two devices, or it is "
      "an old version.",
      "यह उपकरण नहीं बताता कि वह GigaBrowse है, इसलिए यह KDE Connect का कमज़ोर तरीक़ा है। अगर उस पर "
      "GigaBrowse चल रहा है, तो न जोड़ें: दोनों उपकरणों के बीच कोई हो सकता है, या वह पुराना संस्करण है।",
      "Este dispositivo no dice que sea GigaBrowse, así que esta es la forma más débil de KDE "
      "Connect. Si en él funciona GigaBrowse, no lo conectes: puede haber alguien entre los dos "
      "dispositivos, o es una versión antigua.",
      "Dieses Gerät sagt nicht, dass es GigaBrowse ist, darum ist dies der schwächere Weg von KDE "
      "Connect. Läuft darauf GigaBrowse, verbinden Sie es nicht: Vielleicht steht jemand zwischen "
      "den beiden Geräten, oder es ist eine alte Version.",
      "Cet appareil ne dit pas qu’il est GigaBrowse, c’est donc la méthode plus faible de KDE "
      "Connect. Si GigaBrowse y tourne, ne le connectez pas : quelqu’un est peut-être entre les "
      "deux appareils, ou c’est une ancienne version.",
      "Este aparelho não diz que é o GigaBrowse, então este é o modo mais fraco do KDE Connect. Se "
      "o GigaBrowse estiver nele, não conecte: pode haver alguém entre os dois aparelhos, ou é uma "
      "versão antiga.",
      "この機器は GigaBrowse だと名乗っていないため、KDE Connect の弱い方式になります。その機器で "
      "GigaBrowse "
      "が動いているなら、接続しないでください。2台の間に誰かがいるか、古いバージョンの可能性があり"
      "ます。",
      "لا يقول هذا الجهاز إنه GigaBrowse، لذلك فهذه طريقة KDE Connect الأضعف. إن كان GigaBrowse "
      "يعمل عليه فلا توصّله: قد يكون شخص بين الجهازين، أو أن الإصدار قديم."}},
    {{"The other device did not take the question. Open this page there, look for devices, and try "
      "it again.",
      "दूसरे उपकरण ने सवाल नहीं लिया। वहाँ यह पेज खोलें, उपकरण खोजें और फिर कोशिश करें।",
      "El otro dispositivo no aceptó la pregunta. Abre esta página allí, busca dispositivos e "
      "inténtalo de nuevo.",
      "Das andere Gerät hat die Frage nicht angenommen. Öffnen Sie dort diese Seite, suchen Sie "
      "nach Geräten und versuchen Sie es noch einmal.",
      "L’autre appareil n’a pas pris la demande. Ouvrez-y cette page, cherchez des appareils et "
      "réessayez.",
      "O outro aparelho não aceitou a pergunta. Abra esta página lá, procure aparelhos e tente de "
      "novo.",
      "もう一方の機器が要求を受け付けませんでした。そちらでこのページを開いて機器を探し、もう一度試"
      "してください。",
      "لم يقبل الجهاز الآخر الطلب. افتح هذه الصفحة هناك وابحث عن أجهزة ثم حاول مجددًا."}},
    {{"The other device said no.", "दूसरे उपकरण ने मना कर दिया।", "El otro dispositivo dijo que no.",
      "Das andere Gerät hat abgelehnt.", "L’autre appareil a refusé.",
      "O outro aparelho disse não.", "もう一方の機器が拒否しました。", "رفض الجهاز الآخر."}},
    {{"The other device did not follow the pairing steps, so nothing was connected. Somebody "
      "else may be in this network.",
      "दूसरे उपकरण ने जोड़ने का तरीक़ा नहीं माना, इसलिए कुछ नहीं जोड़ा गया। इस नेटवर्क में कोई और हो सकता है।",
      "El otro dispositivo no siguió la forma de conectar, así que no se conectó nada. Puede haber "
      "alguien más en esta red.",
      "Das andere Gerät hat sich nicht an den Ablauf gehalten, darum wurde nichts verbunden. "
      "Vielleicht ist noch jemand in diesem Netz.",
      "L’autre appareil n’a pas suivi la procédure, rien n’a donc été connecté. Quelqu’un d’autre "
      "est peut-être sur ce réseau.",
      "O outro aparelho não seguiu o modo de conectar, então nada foi conectado. Pode haver mais "
      "alguém nesta rede.",
      "もう一方の機器が接続の手順に従わなかったため、接続しませんでした。このネットワークに他の誰か"
      "がいるかもしれません。",
      "لم يلتزم الجهاز الآخر بطريقة التوصيل، فلم يُوصَّل شيء. قد يكون شخص آخر في هذه الشبكة."}},
    {{"Devices asked too often. Look again to go on.",
      "उपकरणों ने बहुत बार पूछा। आगे बढ़ने के लिए फिर से खोजें।",
      "Los dispositivos preguntaron demasiadas veces. Busca de nuevo para seguir.",
      "Geräte haben zu oft gefragt. Suchen Sie noch einmal, um weiterzumachen.",
      "Des appareils ont demandé trop souvent. Relancez la recherche pour continuer.",
      "Aparelhos perguntaram vezes demais. Procure de novo para continuar.",
      "機器からの要求が多すぎました。続けるには、もう一度探してください。",
      "طلبت الأجهزة مرات كثيرة. ابحث من جديد للمتابعة."}},
    {{"Nothing was connected.", "कुछ नहीं जोड़ा गया।", "No se conectó nada.",
      "Es wurde nichts verbunden.", "Rien n’a été connecté.", "Nada foi conectado.",
      "接続しませんでした。", "لم يُوصَّل شيء."}},
};
const size_t words_phones_count = ARRAY_LEN(words_phones);
