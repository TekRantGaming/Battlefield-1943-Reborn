// The words of the next event (event_countdown.h), a part of event_countdown.cpp. The first ones are translated in Reborn's
// lang_strings.inc like every text of the menus; the days and months stand here, in the order of bf1943::lang::Lang.
constexpr const char *kTitle = N_("New Year's Event");
constexpr const char *kUnits[] = {N_("Days"), N_("Hours"), N_("Minutes"), N_("Seconds")};
constexpr const char *kYourTime = N_("Your time");
constexpr const char *kIsOn = N_("On now");
constexpr const char *kDaysShort = N_("{} d");

constexpr const char *kWeekdays[][7] = {
    {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"},
    {"Dimanche", "Lundi", "Mardi", "Mercredi", "Jeudi", "Vendredi", "Samedi"},
    {"Sonntag", "Montag", "Dienstag", "Mittwoch", "Donnerstag", "Freitag", "Samstag"},
    {"Domenica", "Lunedì", "Martedì", "Mercoledì", "Giovedì", "Venerdì", "Sabato"},
    {"Domingo", "Lunes", "Martes", "Miércoles", "Jueves", "Viernes", "Sábado"},
    {"日", "月", "火", "水", "木", "金", "土"},
};
constexpr const char *kMonths[][12] = {
    {"January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December"},
    {"janvier", "février", "mars", "avril", "mai", "juin", "juillet", "août", "septembre", "octobre", "novembre", "décembre"},
    {"Januar", "Februar", "März", "April", "Mai", "Juni", "Juli", "August", "September", "Oktober", "November", "Dezember"},
    {"gennaio", "febbraio", "marzo", "aprile", "maggio", "giugno", "luglio", "agosto", "settembre", "ottobre", "novembre", "dicembre"},
    {"enero", "febrero", "marzo", "abril", "mayo", "junio", "julio", "agosto", "septiembre", "octubre", "noviembre", "diciembre"},
    {"1", "2", "3", "4", "5", "6", "7", "8", "9", "10", "11", "12"},
};
// {0} the weekday, {1} the day, {2} the month.
constexpr const char *kDates[] = {"{0} {1} {2}", "{0} {1} {2}", "{0}, {1}. {2}", "{0} {1} {2}", "{0} {1} de {2}", "{2}月{1}日（{0}）"};
