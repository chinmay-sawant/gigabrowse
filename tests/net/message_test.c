#include "message.h"
#include "net.h"
#include "../test.h"
#include <stdlib.h>

typedef struct Case {
    const char *text, *code;
} Case;

// clang-format off
static const Case cases[] = {
    {"482913 is the OTP for transaction of INR 5,499.00 at AMAZON on your HDFC Bank Credit Card ending 1234. Valid till 10:45:32. Do not share OTP for security reasons.", "482913"},
    {"Dear Customer, 736201 is your SECRET OTP for txn of Rs.2,350.00 on SBI Card ending 7788 at FLIPKART. OTP valid for 10 mins. Pls do not share with anyone.", "736201"},
    {"OTP is 519038 for txn of INR 12000.00 at MakeMyTrip on card ending with 4021. Valid for 5 mins. Never share your OTP. Not you? Call 18605550100 - Axis Bank", "519038"},
    {"Your OTP for Net Banking login is 80431972. It is valid for 100 seconds. Do not share this with anyone. - ICICI Bank", "80431972"},
    {"ICICI Bank: 604417 is the One-Time Password (OTP) for adding the payee RAVI KUMAR, A/c XX9921. Never share OTP, URN, CVV with anyone. SMS BLOCK 9921 to 9215676766 if not you.", "604417"},
    {"Rs 1500 to be debited from A/c XX4455 for UPI mandate. OTP: 220918. Ref 536712340087. Not you? Call 1800 1080", "220918"},
    {"Do not share OTP with anyone. 339201 is OTP to log in to Kotak811. Valid for 3 min. Dial 1860 555 0100 for help", "339201"},
    {"Aadhaar OTP: 771402 is the OTP for Aadhaar (XX8123) (valid for 10 mins). To update Aadhaar, upload documents on myaadhaar.uidai.gov.in or visit Aadhaar Center. Call 1947 for info. -UIDAI", "771402"},
    {"Your OTP for EPFO UAN 100904319456 is 912833. Do not share it.", "912833"},
    {"4821 is your OTP to verify your number with Swiggy. Enjoy your meal! kd7Hs92kLpq", "4821"},
    {"<#> Your Zomato OTP is 902114. Do not share it with anyone. FA+9qCX9VSu", "902114"},
    {"Your Ola OTP is 7731. Share it with the driver AMIT, MH 12 AB 4567, only after boarding.", "7731"},
    {"6194 is OTP for your Uber trip. Your driver arrives in 4 min in KA 05 MN 8812", "6194"},
    {"PNR 2445617890 Train 12951 Coach B4. OTP for boarding point change is 558204", "558204"},
    {"IRCTC: Your OTP for registration is 118822. Valid till 27-12-2026 10:45 hrs", "118822"},
    {"प्रिय ग्राहक, आपका ओटीपी 482913 है। इसे किसी के साथ साझा न करें। - भारतीय स्टेट बैंक", "482913"},
    {"आपका लॉगिन कोड ५३८२०१ है। यह 10 मिनट तक मान्य है।", "538201"},
    {"कार्ड 4321 पर समाप्त, रु 1500 के भुगतान के लिए ओटीपी 903412 है।", "903412"},
    {"আপনার ওটিপি ৭৭১২৩৪। কাউকে জানাবেন না।", "771234"},
    {"உங்கள் ஓடிபி 661209. யாருடனும் பகிர வேண்டாம்.", "661209"},
    {"మీ ఓటీపీ 340912. ఎవరితోనూ పంచుకోవద్దు. 10 నిమిషాలు చెల్లుతుంది.", "340912"},
    {"તમારો ઓટીપી ૪૪૧૨૦૯ છે. કોઈને જણાવશો નહીં.", "441209"},
    {"ನಿಮ್ಮ ಒಟಿಪಿ 118290. ಯಾರೊಂದಿಗೂ ಹಂಚಿಕೊಳ್ಳಬೇಡಿ.", "118290"},
    {"Paytm: Never share this OTP with anyone. OTP is 667 120. Expires in 10 mins.", "667120"},
    {"PhonePe: 48213 is your OTP. Click only if you asked for it: https://phon.pe/v/998231", "48213"},
    {"DigiLocker: OTP to access your documents 402915 (valid for 10 minutes)", "402915"},
    {"Dear Investor, OTP for purchase of INR 25,000 in Folio 9912837465 is 730016 - CAMS", "730016"},
    {"LIC: Policy 883920117, premium Rs 12,450 due 05/01/2027. Your OTP is 294410.", "294410"},
    {"Use 128841 as your OTP to login to MyJio. OTP is confidential.", "128841"},
    {"Airtel: Your one time password is 5820. It will expire in 15 minutes. Helpline 121", "5820"},
    {"Your BSNL recharge of Rs 199 is successful. Txn ID 7781123. Validity 28 days.", NULL},
    {"Rs.5000.00 credited to A/c XX1234 on 27-12-26 by UPI Ref 436712340011. Avl Bal Rs.18,220.45 -SBI", NULL},
    {"Your card ending 4821 was used for INR 3,200 at BIG BAZAAR on 27/12/2026 14:22. Not you? Call 18005550161", NULL},
    {"OTP for order 88213 is 4419. Share with the delivery partner. Amount Rs 1240 paid.", "4419"},
    {"Your GSTIN OTP is 700812 and is valid for 10 minutes only.", "700812"},
    {"Your VI PIN is 2291. PUK 98127734.", "2291"},
    {"Dear customer, your transaction password (OTP) for Rs. 9,999 at CROMA is: 610094. Card xx7712.", "610094"},
    {"HDFC Bank: OTP is 337102 for INR 899 at NETFLIX on Card x5510. Txn ID: NF882113", "337102"},
    {"Your Zerodha login code: 009182", "009182"},
    {"Flipkart: Use OTP 731 902 to log in to your account. DO NOT SHARE this code with anyone including Flipkart delivery agents.", "731902"},
    {"G-482913 is your Google verification code.", "482913"},
    {"G-482913 is your Google verification code. Don't share your code with anyone.", "482913"},
    {"Your code is 482 913. Do not share it", "482913"},
    {"Your WhatsApp code: 482-913\n\nYou can also tap on this link to verify your phone: v.whatsapp.com/482913\nDon't share this code with others", "482913"},
    {"Your WhatsApp Business code 771-024. Don't share this code with others rJbA/XP1K+V", "771024"},
    {"Telegram code: 58213\n\nYou can also tap on this link to log in: https://t.me/login/58213", "58213"},
    {"Login code: 71283. Do not give this code to anyone, even if they say they are from Telegram!\n\nThis code can be used to log in to your Telegram account. We never ask it for anything else.", "71283"},
    {"Your Apple Account code is: 204817. Don't share it with anyone.\n@apple.com #204817 %apple.com", "204817"},
    {"FB-48213 is your Facebook confirmation code", "48213"},
    {"123456 is your Facebook code\nH29Q+Fsn4Sr", "123456"},
    {"Use 7731904 as Microsoft account security code", "7731904"},
    {"Microsoft access code: 4417", "4417"},
    {"Your Amazon verification code is: 550912. Don't share it with anyone.", "550912"},
    {"829104 is your Amazon OTP. Do not share it with anyone.", "829104"},
    {"[GitHub] Your authentication code is 338201.\n\n@github.com #338201", "338201"},
    {"Your Steam verification code is X7K9P", "X7K9P"},
    {"Hi arry, here is the Steam Guard code you need to login to account arry_77:\n\nH4K2V\n\nThis email was generated because of a login attempt from 203.0.113.9.", "H4K2V"},
    {"Your Uber code is 4471. Never share this code. Reply STOP ALL to +44 7700 900123 to unsubscribe.", "4471"},
    {"Your Airbnb verification code is: 663120. Don't share this code with anyone; our employees will never ask for the code.", "663120"},
    {"[TikTok] 928374 is your verification code, valid for 5 minutes. To keep your account safe, never forward this code.", "928374"},
    {"Your Instagram code is 730 219. Don't share it. SIYRxKrru1t", "730219"},
    {"LinkedIn: Your verification code is 440192.", "440192"},
    {"Your Twilio verification code is: 8821", "8821"},
    {"Discord: your security code is 119203", "119203"},
    {"Your PayPal code is 903311. It expires in 10 minutes. PayPal will never call you to ask for it.", "903311"},
    {"PayPal: 440 912 is your security code. Don't share your code.", "440912"},
    {"Chase: DON'T share. Use code 71920384 to confirm you're signing in. We'll NEVER call to ask for this code. Call 1-800-555-0199 if you didn't request it.", "71920384"},
    {"Wells Fargo: Do not share this code. We will never call you or text you for it. Code 224190. Reply HELP for help.", "224190"},
    {"Citi: Your One-Time PIN is 662104. This PIN expires in 10 minutes. Text HELP for help or call 1-800-555-0137.", "662104"},
    {"Barclays: NEVER share this code. Use 449120 to approve GBP 45.00 to TESCO STORES 3345 with card ending 9012.", "449120"},
    {"Monzo: 113 208 is the code to log in. Never share it.", "113208"},
    {"HMRC: 771209 is your access code. Use it within 15 minutes.", "771209"},
    {"NHS login: your security code is 550138. It expires in 10 minutes.", "550138"},
    {"Your Slack confirmation code is ABC-D2F", "ABC-D2F"},
    {"Your temporary Slack sign-in code is K7Q-2MX. This code expires in 15 minutes.", "K7Q-2MX"},
    {"Enter this code to sign in: 0 4 8 2 1 9", "048219"},
    {"Your verification code\n\n837 192\n\nThe code is valid for 30 minutes. If you did not ask for it, you can ignore this mail.\n\n© 2026 Example Inc., 1600 Main Street, 94043", "837192"},
    {"Verify your email address\nTo finish signing up, enter this code:\n\n529104\n\nThis code will expire in 24 hours.\nExample Ltd, 71 High Street, London", "529104"},
    {"Hello,\n\nWe received a request to sign in to your account on 27 December 2026 at 14:22.\n\nVerification code: 661042\n\nThanks,\nThe Team", "661042"},
    {"Your ChatGPT code is 482913", "482913"},
    {"Your Notion login code is 8kd-22f-x01", NULL},
    {"Stripe: 229-104 is your verification code. Never share this with anyone.", "229104"},
    {"Revolut verification code: 339-102. Never share this code with anyone, ever.", "339102"},
    {"Wise: 992013 is your code to pay 250.00 EUR to Netflix. Only enter it on wise.com.", "992013"},
    {"Coinbase: Your verification code is 7712093. Don't share this code with anyone.", "7712093"},
    {"DoorDash: Your verification code is 204410. Dasher will never ask. Msg&data rates may apply.", "204410"},
    {"Lyft: 192834 is your code. It expires at 10:45 PM.", "192834"},
    {"Your Netflix verification code is 5521. Do not share it.", "5521"},
    {"Your one-time passcode for account ending in 7781 is 330192.", "330192"},
    {"Transaction code: 551203 for USD 1,249.00 at BEST BUY #1123, card *4412.", "551203"},
    {"Your Okta code is \"720913\".", "720913"},
    {"Your code (730184) will expire in 5 minutes", "730184"},
    {"Auth code\xE2\x80\x8B: \xE2\x80\x8E" "48\xE2\x80\x8B" "2913", "482913"},
    {"Code: \xEF\xBC\x94\xEF\xBC\x98\xEF\xBC\x92\xEF\xBC\x99\xEF\xBC\x91\xEF\xBC\x93", "482913"},
    {"Here's your login code: 48\xC2\xA0" "29\xC2\xA0" "13", "482913"},
    {"482913", "482913"},
    {"  482 913\n", "482913"},
    {"G-482913", "482913"},
    {"4-8-2-9-1-3", "482913"},
    {"0042", "0042"},
    {"Use 482913 to sign in to Example.", "482913"},
    {"Example: 661 204. Valid for 2 minutes.", "661204"},
    {"Your Example code is 482913.\n\n@example.com #482913", "482913"},
    {"@example.com #A1B2C3", "A1B2C3"},
    {"Pay 20 EUR at shop.example?\n@shop.example #771204 @bank.example", "771204"},
    {"something @example.com #747723", "747723"},
    {"Tu código de verificación es 482913. No lo compartas con nadie.", "482913"},
    {"BBVA: 730182 es tu clave de un solo uso para comprar 45,90 EUR en ZARA con la tarjeta terminada en 4412.", "730182"},
    {"Santander: la clave para confirmar la transferencia de 1.250,00 € a la cuenta ES12**3391 es 88120394.", "88120394"},
    {"Su codigo CaixaBank es: 551 209. Si no ha sido usted, llame al 900 404 090.", "551209"},
    {"482913 es tu código de WhatsApp. No lo compartas.", "482913"},
    {"Tu pedido 829104 ha sido enviado. Llegará el 28/12/2026.", NULL},
    {"Mercado Libre: tu código es 220194. Vence en 10 minutos.", "220194"},
    {"Ihr Bestätigungscode lautet 482913. Gültig für 10 Minuten.", "482913"},
    {"Ihre mobileTAN für die Überweisung über 250,00 EUR auf Konto DE89...3000 lautet: 731904", "731904"},
    {"Sparkasse: TAN 402913 für Zahlung 89,90 EUR an ZALANDO, Karte endet auf 5512. Geben Sie die TAN niemals weiter.", "402913"},
    {"Dein Anmeldecode: 55 91 02. Teile ihn mit niemandem.", "559102"},
    {"DHL: Ihre Sendung 00340434161094 kommt am 28.12.2026 zwischen 10:00 und 12:00 Uhr.", NULL},
    {"Dein Einmalpasswort ist 119 204 und gilt 5 Minuten", "119204"},
    {"Ihre Bestellung 771204 wurde versandt.", NULL},
    {"Votre code de vérification est 482913. Ne le partagez pas.", "482913"},
    {"BNP Paribas : le code pour valider votre achat de 45,90 EUR chez FNAC avec la carte se terminant par 8812 est 603 918.", "603918"},
    {"Saisissez 24819203 pour confirmer votre paiement de 120,00 €. Code valable 5 min.", "24819203"},
    {"Doctolib : votre code de connexion est le 550192", "550192"},
    {"Votre commande 551203 est prête. Retrait jusqu'à 19:30, 12 rue de Rivoli, 75001 Paris.", NULL},
    {"Le mot de passe à usage unique : 7710 3391", "77103391"},
    {"Il tuo codice di verifica è 482913. Non condividerlo con nessuno.", "482913"},
    {"Intesa Sanpaolo: codice O-Key SMS 73019284 per il pagamento di 59,00 EUR", "73019284"},
    {"Poste Italiane: per autorizzare 25,00 euro usa il codice 402918. Carta che termina con 3321.", "402918"},
    {"Seu código de verificação é 482913. Não compartilhe.", "482913"},
    {"Nubank: use o código 5519 para confirmar a compra de R$ 129,90 no cartão final 4410.", "5519"},
    {"MB WAY: o seu código é 339102, válido por 5 minutos", "339102"},
    {"Je verificatiecode is 482913. Deel deze code niet.", "482913"},
    {"ING: gebruik code 771920 om in te loggen. Vragen? Bel 020 22 888 00.", "771920"},
    {"Din verifieringskod är 482913. Dela den inte.", "482913"},
    {"Din engangskode er 771203", "771203"},
    {"Vahvistuskoodi on 55120", "55120"},
    {"Twój kod weryfikacyjny to 482913. Nie udostępniaj go nikomu.", "482913"},
    {"mBank: Operacja nr 3, przelew na 250,00 PLN, rachunek 11..2233. Hasło: 73019284", "73019284"},
    {"Váš ověřovací kód je 482913. Nikomu ho nesdělujte.", "482913"},
    {"Codul tău de verificare este 482913", "482913"},
    {"Az ellenőrző kódod: 771203. Ne add meg senkinek!", "771203"},
    {"Ο κωδικός επαλήθευσης είναι 482913. Μην τον μοιραστείτε.", "482913"},
    {"Код: 48291. Никому его не сообщайте.", "48291"},
    {"Ваш код подтверждения 482913. Никому не говорите код.", "482913"},
    {"Сбербанк: вход в СберБанк Онлайн. Пароль: 73019. НИКОМУ НЕ СООБЩАЙТЕ ПАРОЛЬ", "73019"},
    {"Покупка 1 250р, карта *4412, OZON. Код 6612. Никому его не говорите", "6612"},
    {"Т-Банк. Никому не говорите код 7719! Вход в 14:22", "7719"},
    {"Ваш заказ 551203 готов. Ждем до 30.12.2026. Тел. 88005553535", NULL},
    {"Ваш код Приват24: 4412. Нікому не повідомляйте.", "4412"},
    {"Doğrulama kodunuz: 482913. Kimseyle paylaşmayın.", "482913"},
    {"4412 ile biten kartınızla 250,00 TL işlem için şifreniz 730192", "730192"},
    {"482913 WhatsApp doğrulama kodun. Bu kodu kimseyle paylaşma.", "482913"},
    {"رمز التحقق الخاص بك هو 482913. لا تشاركه مع أحد.", "482913"},
    {"رمز التحقق: ٤٨٢٩١٣ صالح لمدة ١٠ دقائق", "482913"},
    {"الراجحي: رمز الدخول 7712 للبطاقة المنتهية بـ 4410 بمبلغ 250.00 ريال", "7712"},
    {"تم خصم 250 ريال من بطاقة 4412 لدى جرير", NULL},
    {"کد تایید شما: ۴۸۲۹۱۳", "482913"},
    {"آپ کا کوڈ 551203 ہے۔ کسی کو نہ بتائیں۔", "551203"},
    {"קוד האימות שלך הוא 482913. אין למסור לאחרים.", "482913"},
    {"【支付宝】验证码：482913，您正在登录，5分钟内有效。请勿泄露给他人。", "482913"},
    {"【淘宝网】482913是您的验证码，有效期10分钟，如非本人操作请忽略。", "482913"},
    {"【招商银行】您尾号4412的信用卡在京东消费250.00元，验证码730192，请勿转发。客服电话95555", "730192"},
    {"【微信】你的登录验证码为 771 203。", "771203"},
    {"【顺丰速运】您的快递订单551203已签收，如有疑问致电95338。", NULL},
    {"【台新銀行】您的OTP為88120394，請於3分鐘內輸入。", "88120394"},
    {"您的驗證碼是 482913，請勿告訴他人", "482913"},
    {"認証コード：482913\nこのコードを他の人に教えないでください。", "482913"},
    {"あなたの確認コードは482913です。10分間有効です。", "482913"},
    {"【楽天カード】下4桁4412のカードで5,500円のご利用。ワンタイムパスワードは73019284です。", "73019284"},
    {"ご注文番号551203の商品を発送しました。", NULL},
    {"[Web발신]\n[카카오] 인증번호 482913 을 입력해주세요.", "482913"},
    {"[네이버] 인증번호는 771203입니다. 타인에게 알려주지 마세요. 고객센터 1588-3820", "771203"},
    {"[국민은행] 카드 4412 로 끝나는 승인 25,000원 12/27 14:22", NULL},
    {"รหัส OTP ของคุณคือ 482913 (Ref: XKQP) ใช้ได้ภายใน 5 นาที", "482913"},
    {"Mã xác thực của bạn là 482913. Không chia sẻ với bất kỳ ai.", "482913"},
    {"Vietcombank: OTP 771203, giao dịch 250.000 VND, tài khoản 0071000123456", "771203"},
    {"Kode verifikasi Anda adalah 482913. JANGAN bagikan ke siapa pun.", "482913"},
    {"Gojek: JANGAN BERI KODE INI KE SIAPA PUN. Kode OTP: 5519", "5519"},
    {"Dear SBI UPI User, your a/c XX2210 debited for Rs450 on 27Dec26. OTP 118204 to set UPI PIN. If not done by u, call 1800555010", "118204"},
    {"830112 is your One Time Password to approve payment of Rs. 3,499 to Reliance Digital using Axis Bank Card no. XX8812. Valid till 27-12-2026 14:25:10 IST.", "830112"},
    {"Alert! You are paying INR 18,000 to CRED. OTP - 552810. NEVER SHARE IT, even with Bank staff.", "552810"},
    {"BHIM: 90213 is the verification code for your mobile 98XXXXXX12", "90213"},
    {"Punjab National Bank: OTP for beneficiary addition (A/c 0123000100123456) is 440917. Do not disclose.", "440917"},
    {"Your BookMyShow OTP is 3391. Booking ID WX8K2PL for 2 tickets.", "3391"},
    {"आपके खाते XX4412 से रु 2,000 निकासी के लिए ओटीपी: 730192। वैधता 5 मिनट।", "730192"},
    {"CoWIN: Your OTP to download the certificate is 201944. It will be valid for 3 minutes.", "201944"},
    {"Tatkal booking open from 10:00. Train 12302 on 28-Dec. Fare Rs 2415.", NULL},
    {"Your electricity bill of Rs 1840 for K No 210445612 is due on 05-01-2027", NULL},
    {"Reddit: 201 776 is your login code", "201776"},
    {"Your Dropbox security code is 660129. Happy Dropboxing!", "660129"},
    {"Yahoo: Your account key is 77120934", "77120934"},
    {"Zoom: code 331208 to join meeting 881 2203 4417", "331208"},
    {"Your Signal registration code: 771-920\n\nDo not share it", "771920"},
    {"AMEX: SafeKey code 330912 for purchase of $82.10 at UBER. We will never contact you for this code. Not you? Call 1-800-555-0148", "330912"},
    {"Capital One: Your temp code is 551204. Use it to verify your identity. Expires 10:42 AM ET", "551204"},
    {"Bank of America: 881204 is your authorization code which expires in 10 minutes. If you didn't request the code, call 1.800.933.6262 for assistance.", "881204"},
    {"IRS: Your account security code is 120394. Do not share.", "120394"},
    {"Shopify: 7712 is your code to pay at North Shoes. Order #88123 total $129.00", "7712"},
    {"Please verify your device. Browser: Example 131, macOS 26.2. IP 203.0.113.44. Device verification code: 448102", "448102"},
    {"Confirm it's you. Type 91 on your phone to sign in", NULL},
    {"Your package 9400111899223 is out for delivery. Pickup code 4471", "4471"},
    {"Tu código de Bizum para el pago de 35,00 € a María es 881204. Caduca en 5 min.", "881204"},
    {"Código 5512 para entrar en Cabify", "5512"},
    {"Klarna: Dein Code lautet 330 129. Gib ihn nicht weiter.", "330129"},
    {"PayPal: Ihr Sicherheitscode ist 771 204. Er läuft in 10 Minuten ab.", "771204"},
    {"Ameli : 551 204 est votre code de sécurité, valable 15 minutes.", "551204"},
    {"Crédit Agricole : paiement de 89,00 EUR sur CDISCOUNT le 27/12 a 14h22. Votre code : 77120394", "77120394"},
    {"Allegro: kod do logowania 551204, ważny 5 minut", "551204"},
    {"Авито: 551204 — код подтверждения. Никому не говорите", "551204"},
    {"Госуслуги. Код подтверждения: 7712. Звонят и просят код? Это мошенники", "7712"},
    {"Yemeksepeti giris kodunuz 5512. 3 dakika gecerlidir.", "5512"},
    {"رمز التفعيل الخاص بك في نون هو 5512 ولا تشاركه مع أي شخص", "5512"},
    {"【美团】551204（登录验证码），工作人员不会向您索要，请勿向任何人泄露。", "551204"},
    {"【中国银行】您正在进行网上支付，金额1,280.00元，动态口令77120394，3分钟内有效。", "77120394"},
    {"LINE 認証番号 551204 を入力してください。30分以内", "551204"},
    {"[토스] 본인확인 인증번호[551204]를 화면에 입력해주세요", "551204"},
    {"Kode OTP Tokopedia: 5512. Berlaku 5 menit. Hubungi 1500 412 bila bukan Anda.", "5512"},
    {"Shopee: Ma xac minh cua ban la 551204, co hieu luc trong 10 phut", "551204"},
    {"Hi, the meeting is at 10:45 in room 4821. See you!", NULL},
    {"Use promo code SAVE20 for 20% off orders above $1500", NULL},
    {"Your account 48291300 was charged $1,250.00 on 12/27/2026", NULL},
    {"Call me at +1 415 555 0132 or 98765 43210", NULL},
    {"Your old code 111222 has expired. Your new code is 333444", NULL},
    {"Codes: 111222, 333444", NULL},
    {"Backup codes: 1122 3344, 5566 7788, 9900 1122", NULL},
    {"Your flight AI 2041 departs at 06:30 from gate 4412", NULL},
    {"The year 2026 was good", NULL},
    {"Ship to 1600 Amphitheatre Parkway, Mountain View, CA 94043", NULL},
    {"Happy birthday!", NULL},
    {"", NULL},
    {"Never share your PIN or code with anyone.", NULL},
    {"Your PIN code 560001 is now served by BlueDart", NULL},
    {"https://example.com/verify?code=482913", NULL},
    {"Invoice 20261227 is due. Total EUR 4829.13", NULL},
    {"Your verification code was sent to the number ending in 4412", NULL},
    {"Tracking 1Z999AA10123456784, 2026-12-27, 12-34-56-78", NULL},
    {"Reply YES to 63975 to confirm your appointment on Dec 28 2026 at 0930", NULL},
};
// clang-format on

/**
 * Read every message of the table and count those that are read as they should be.
 * @return (void)
 */
static void table(void) {
    int right = 0;
    for (size_t i = 0; i < ARRAY_LEN(cases); i++) {
        MessageCode m;
        const bool any  = message_code(str_c(cases[i].text), &m);
        const bool same = cases[i].code ? any && !strcmp(m.code, cases[i].code) : !any;
        right += same;
        if (!same)
            printf("read as %s, not %s: %s\n", any ? m.code : "nothing",
                   cases[i].code ? cases[i].code : "nothing", cases[i].text);
    }
    printf("%d of %zu messages are read rightly\n", right, ARRAY_LEN(cases));
    CHECK(right == ARRAY_LEN(cases));
}

/**
 * Codes that say what site they are for.
 * @return (void)
 */
static void sites(void) {
    static const struct {
        const char *text, *at, *top;
        bool is;
    } of[] = {
        {"Code 482913\n@example.com #482913", "https://example.com", "https://example.com/in",
         true},
        {"@example.com #482913", "https://login.example.com", "https://login.example.com/", true},
        {"@login.example.com #482913", "https://example.com", "https://example.com/", true},
        {"@example.com #482913", "https://examp1e.com", "https://examp1e.com/", false},
        {"@example.com #482913", "https://example.com.evil.net", "https://example.com.evil.net/",
         false},
        {"@example.com #482913", "https://example.com", "https://evil.net/", false},
        {"@shop.example #48 @bank.example", "https://bank.example", "https://shop.example/", true},
        {"@shop.example #48 @bank.example", "https://shop.example", "https://shop.example/", false},
        {"@example.com #482913 %later", "https://example.com", "https://example.com/", true},
        {"@!! #482913", "https://example.com", "https://example.com/", false},
        {"Your code is 482913", "https://evil.net", "https://evil.net/", true}};

    for (size_t i = 0; i < ARRAY_LEN(of); i++) {
        MessageCode m;
        CHECK(message_code(str_c(of[i].text), &m));
        if (message_code_for(&m, str_c(of[i].at), str_c(of[i].top)) != of[i].is) {
            CHECK(!"the site of a code");
            printf("%s at %s in %s\n", of[i].text, of[i].at, of[i].top);
        }
    }
    MessageCode m;
    CHECK(message_code(S("Use 482913 to sign in"), &m) && !m.called);
    CHECK(message_code(S("Your code: 482913"), &m) && m.called && !*m.host);
}

/**
 * Texts with one link, with none and with several.
 * @return (void)
 */
static void links(void) {
    static const struct {
        const char *text, *link;
    } of[] = {{"https://example.com/a?b=1#c", "https://example.com/a?b=1#c"},
              {"Look at this: https://example.com/a.", "https://example.com/a"},
              {"Look (https://example.com/a_(b)) here", "https://example.com/a_(b)"},
              {"\"HTTP://Example.com/x\", he said", "HTTP://Example.com/x"},
              {"Your parcel: amzn.in/d/8xKq2", "amzn.in/d/8xKq2"},
              {"see www.example.org!", "www.example.org"},
              {"点击https://t.cn/A6x查看详情", "https://t.cn/A6x"},
              {"見て https://ja.wikipedia.org/wiki/日本 ね", "https://ja.wikipedia.org/wiki/日本"},
              {"https://a.com/ twice: https://a.com/", "https://a.com/"},
              {"first\nhttps://example.com/long\nlast", "https://example.com/long"},
              {"“https://example.com/q”", "https://example.com/q"},
              {"https://a.com/1 or https://a.com/2", NULL},
              {"mail me@example.com/x or 1/2.5/3", NULL},
              {"and/or, e.g. this.That/other, version 1.2/3", NULL},
              {"nothing here", NULL},
              {"https:// ", NULL},
              {"", NULL}};

    for (size_t i = 0; i < ARRAY_LEN(of); i++) {
        Str l;
        const bool any = message_link(str_c(of[i].text), &l);
        CHECK(any == (of[i].link != NULL));
        CHECK_STR(l, str_c(any ? of[i].link : NULL));
    }
}

/**
 * Damaged and mixed messages do no harm, and long ones take no time.
 * @return (void)
 */
static void hostile(void) {
    static const char* const bits[] = {
        "1",  "12", "482913",       "-",    " ",        "@",    "#", ".", "/",     "://", "code",
        "G-", "\n", "\xE0\xA5\xAB", "\xFF", "\xE2\x80", "www.", "x", "A", "a.co/", ":"};
    srand(7);
    for (int i = 0; i < 40000; i++) {
        Buf b = {0};
        for (int k = rand() % 30; k > 0; k--)
            if (rand() % 6)
                buf_puts(&b, str_c(bits[(size_t)rand() % ARRAY_LEN(bits)]));
            else
                buf_puts(&b, str_sub(str_c(cases[(size_t)rand() % ARRAY_LEN(cases)].text),
                                     (size_t)rand() % 90, (size_t)rand() % 200));
        char* whole = xmalloc(b.n + 1);
        memcpy(whole, b.p ? b.p : "", b.n);
        MessageCode m;
        Str l;
        if (message_code(str_n(whole, b.n), &m))
            CHECK(*m.code && memchr(m.code, 0, sizeof m.code));
        if (message_link(str_n(whole, b.n), &l))
            CHECK(l.p >= whole && l.p + l.n <= whole + b.n);
        free(whole);
        buf_free(&b);
    }
    static const char* const over[] = {"1 ", "1-", "a.b/", "code ", "://", "a.", "@", "482913 "};
    for (size_t i = 0; i < ARRAY_LEN(over); i++) {
        Buf b = {0};
        while (b.n < 200000)
            buf_puts(&b, str_c(over[i]));
        for (size_t n = 5900; n <= b.n; n += 194100) {
            MessageCode m;
            Str l;
            const f64 t = cpu_ms();
            message_code(str_sub(buf_str(&b), 0, n), &m);
            message_link(str_sub(buf_str(&b), 0, n), &l);
            CHECK(cpu_ms() - t < 400);
        }
        buf_free(&b);
    }
}

/**
 * Run the tests.
 * @return (int)
 */
int main(void) {
    table();
    sites();
    links();
    hostile();
    TEST_DONE();
}
