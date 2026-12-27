#ifndef MESSAGE_WORDS_H
#define MESSAGE_WORDS_H
#include <stddef.h>

// clang-format off
static const char* const words_code[] = {
    "otp", "otps", "~passcode~", "~password~", "~code~", "pin", "account key", "mpin", "tan", "~tan", "2fa", "token",
    "verification", "código", "codigo", "clave", "contraseña", "senha", "codice", "cod", "~passwort", "~kennwort",
    "~kode~", "kod~", "kód~", "koodi", "~codul~", "hasło", "heslo", "lösenord", "salasana", "wachtwoord", "kata sandi",
    "mot de passe", "şifre~", "mã", "mật khẩu", "код~", "~код", "пароль", "κωδικός", "κωδικο~",
    "~验证码~", "~驗證碼~", "~校验码~", "~動態碼~", "~动态码~", "~动态密码~", "~動態密碼~", "~确认码~", "~確認碼~", "~验证代码~", "~口令~",
    "~認証コード~", "~確認コード~", "~コード~", "~パスワード~", "~認証番号~", "~確認番号~", "~暗証番号~", "~인증번호~", "~인증 번호~", "~인증코드~", "~코드~", "~비밀번호~",
    "~ओटीपी~", "~कोड~", "~पासवर्ड~", "~पिन~", "~ওটিপি~", "~কোড~", "~ஓடிபி~", "~ஓடீபி~", "~குறியீடு~", "~ఓటీపీ~", "~కోడ్~",
    "~ಒಟಿಪಿ~", "~ಕೋಡ್~", "~ઓટીપી~", "~કોડ~", "~ਓਟੀਪੀ~", "~ਕੋਡ~", "~ഒടിപി~", "~കോഡ്~", "~رمز~", "~كود~", "~الرمز~", "~کد~", "~کوڈ~",
    "~رمزك~", "~קוד~", "~סיסמ~", "~รหัส~", NULL};

static const char* const words_other[] = {
    "ending", "ending in", "ending with", "ending on", "ends with", "ends in", "a/c", "ac", "acct", "account", "acc", "card", "card no",
    "ref", "ref no", "reference", "order", "order no", "txn", "txn id", "transaction", "transaction id", "invoice", "booking", "pnr", "flight",
    "ticket", "call", "phone", "tel", "telephone", "mobile", "helpline", "dial", "toll free", "zip", "zip code", "zipcode", "postcode",
    "post code", "postal code", "pincode", "pin code", "promo", "promo code", "promocode", "coupon", "coupon code", "voucher", "voucher code",
    "discount code", "offer code", "referral code", "gift code", "qr code", "~barcode~", "area code", "country code", "error code", "source code",
    "dress code", "code of", "sms to", "send to", "policy", "consumer no", "customer id", "user id", "employee", "gate", "room",
    "locker", "extension", "ext", "tracking", "awb", "folio", "loan", "bill", "ifsc", "ifsc code", "swift code", "sort code",
    "terminada en", "terminado en", "termina en", "terminación", "pedido", "tarjeta", "cuenta", "llame al", "llama al", "teléfono", "factura",
    "código postal", "código promocional", "se terminant par", "finissant par", "terminant par", "commande", "carte", "compte", "appelez le",
    "facture", "code postal", "code promo", "endet auf", "endend auf", "endziffer", "endziffern", "endung", "~bestellung", "bestellnummer",
    "~karte", "konto", "rechnung", "rufnummer", "postleitzahl", "plz", "gutscheincode", "rabattcode", "che termina con", "ordine", "carta",
    "conto", "chiama", "chiama il", "codice postale", "codice sconto", "final", "terminado em", "cartão", "conta", "ligue", "ligue para",
    "eindigend op", "bestelling", "karty", "zamówienie", "zamówienia", "nr", "kortet", "ordre", "карта", "карты", "карте", "картой", "счет", "счета",
    "счёт", "счёта", "заказ", "заказа", "заказу", "тел", "звоните", "телефон", "телефону", "номер", "промокод", "~картки", "замовлення",
    "~尾号~", "~尾號~", "~末四位~", "~订单~", "~訂單~", "~订单号~", "~卡号~", "~电话~", "~電話~", "~致电~", "~拨打~", "~邮政编码~", "~下4桁~", "~下４桁~",
    "~末尾~", "~注文~", "~注文番号~", "~郵便番号~", "~クーポンコード~", "~会員番号~", "~주문번호~", "~주문~", "~전화~", "~고객센터~", "~카드~", "~쿠폰코드~",
    "~कार्ड~", "~खाता~", "~खाते~", "~ऑर्डर~", "~कॉल~", "~समाप्त~", "~المنتهية~", "~تنتهي~", "~بطاقة~", "~حساب~", "~الطلب~", "~طلب~", "~اتصل~",
    "ile biten", "sipariş", "siparişiniz", "hesap", "kart", "berakhiran", "pesanan", "rekening", "hubungi", "đơn hàng", "tài khoản", "~บัตร~", "~บัญชี~", NULL};

static const char* const words_is[] = {
    "is", "are", "as", "es", "ist", "lautet", "est", "é", "è", "er", "är", "on", "to", "jest", "je", "to jest", "use", "enter", "usa", "utilisez", "saisissez", "entrez", "ingrese", "introduce", "introduzca", "inserisci", "insira", "digite", "gebruik", "введите", "adalah", "ialah", "là", "este", "is now", "number", "no", "no.",
    "~是~", "~为~", "~為~", "~は~", "~은~", "~는~", "~है~", "~হল~", "~হলো~", "~ஆகும்~", "~هو~", "~هي~", "~است~", "~ہے~", "~הוא~", "~คือ~", NULL};

static const char* const words_ending[] = {
    "ile biten", "~पर समाप्त~", "~से समाप्त~", "~पर खत्म~", "~で終わる~", "~로 끝나는~", "~으로 끝나는~", "~结尾~", "~結尾~", NULL};

static const char* const words_money[] = {
    "rs", "inr", "₹", "$", "us$", "€", "£", "¥", "₩", "₽", "₺", "₫", "₦", "฿", "usd", "eur", "euro", "euros", "gbp", "aed", "sar", "qar", "kwd", "egp",
    "cny", "rmb", "jpy", "krw", "brl", "r$", "mxn", "try", "tl", "rub", "руб", "руб.", "грн", "php", "idr", "rp", "myr", "rm", "sgd", "pkr", "bdt", "tk",
    "lkr", "npr", "zar", "ngn", "kes", "ksh", "chf", "sek", "nok", "dkk", "kr", "pln", "zł", "czk", "kč", "huf", "ft", "ron", "lei", "vnd", "đ", "dollars", "rupees", "pesos",
    "points", "pts", "~円~", "~元~", "~원~", "~रुपये~", "~रु~", "~টাকা~", "~ريال~", "~درهم~", "~جنيه~", "~บาท~", NULL};

static const char* const words_time[] = {
    "s", "sec", "secs", "second", "seconds", "min", "mins", "minute", "minutes", "h", "hr", "hrs", "hour", "hours", "day", "days", "am", "pm", "uhr", "minutos",
    "segundos", "horas", "minuten", "sekunden", "stunden", "minuti", "secondi", "secondes", "heures", "minut", "мин", "минут", "секунд", "час", "часов", "dakika",
    "saniye", "menit", "phút", "~分~", "~秒~", "~小时~", "~時間~", "~분~", "~초~", "~मिनट~", "~دقائق~", "~دقيقة~", "~นาที~", NULL};

static const char* const words_month[] = {
    "jan", "january", "feb", "february", "mar", "march", "apr", "april", "may", "jun", "june", "jul", "july", "aug", "august", "sep", "sept",
    "september", "oct", "october", "nov", "november", "dec", "december", "januar", "februar", "märz", "mai", "juni", "juli", "oktober", "dezember",
    "enero", "febrero", "marzo", "abril", "mayo", "junio", "julio", "agosto", "septiembre", "octubre", "noviembre", "diciembre", "décembre",
    "janvier", "dicembre", "dezembro", "©", NULL};
// clang-format on
#endif
