#include "tables.h"

const WordRow words_engine[] = {
    {{"This Month", "इस महीने", "Este mes", "Dieser Monat", "Ce mois-ci", "Este mês", "今月",
      "هذا الشهر"}},
    {{"This Week", "इस सप्ताह", "Esta semana", "Diese Woche", "Cette semaine", "Esta semana", "今週",
      "هذا الأسبوع"}},
    {{"Now", "अभी", "Ahora", "Jetzt", "Maintenant", "Agora", "現在", "الآن"}},
    {{"dd", "दिन", "dd", "TT", "jj", "dd", "dd", "يوم"}},
    {{"mm", "माह", "mm", "MM", "mm", "mm", "mm", "شهر"}},
    {{"yyyy", "वर्ष", "aaaa", "JJJJ", "aaaa", "aaaa", "yyyy", "سنة"}},
};
const size_t words_engine_count = ARRAY_LEN(words_engine);
