/*
 * library_app — параллельная генерация и обработка данных БД "Библиотека"
 * Стек: C++17 + SQLite3 + OpenMP
 * WSL2 Ubuntu
 *
 * Сборка:
 *   sudo apt install libsqlite3-dev
 *   g++ -std=c++17 -O2 -fopenmp main.cpp -lsqlite3 -o library_app
 *
 * Запуск:
 *   ./library_app seq 100000
 *   ./library_app par 100000 4
 */

#include <iostream>
#include <string>
#include <vector>
#include <algorithm>
#include <chrono>
#include <stdexcept>
#include <cstring>
#include <omp.h>
#include <sqlite3.h>

// ─────────────────────────────────────────────────────────────────────────────
// Структуры данных
// ─────────────────────────────────────────────────────────────────────────────

struct Genre {
    int id;
    std::string name;
    std::string description;
};

struct Author {
    int id;
    std::string name;
    std::string country;
};

struct Book {
    int id;
    std::string title;
    int author_id;
    int genre_id;
    int year;
};

struct Reader {
    int id;
    std::string name;
    std::string email;
    std::string city;
};

struct Borrowing {
    int id;
    int reader_id;
    int book_id;
    std::string borrow_date;
    std::string return_date;
    int returned;   // 0 или 1
};

struct LibraryData {
    std::vector<Genre>     genres;     // справочник — генерируется один раз
    std::vector<Author>    authors;
    std::vector<Book>      books;
    std::vector<Reader>    readers;
    std::vector<Borrowing> borrowings;
};

// ─────────────────────────────────────────────────────────────────────────────
// Справочные массивы реальных данных
// ─────────────────────────────────────────────────────────────────────────────

// 10 жанров — будут вставлены в таблицу genres как справочник
static const std::vector<std::pair<std::string,std::string>> GENRE_DATA = {
    {"Фантастика",      "Научная фантастика и фэнтези"},
    {"Детектив",        "Детективы и триллеры"},
    {"Роман",           "Любовные и исторические романы"},
    {"Поэзия",          "Стихи и поэмы"},
    {"История",         "Историческая литература и документалистика"},
    {"Биография",       "Биографии и мемуары"},
    {"Наука",           "Научно-популярная литература"},
    {"Приключения",     "Приключенческая и путешествия"},
    {"Ужасы",           "Хоррор и мистика"},
    {"Классика",        "Мировая классическая литература"}
};

static const std::vector<std::string> AUTHOR_FIRST = {
    "Александр","Михаил","Иван","Сергей","Дмитрий",
    "Николай","Андрей","Владимир","Алексей","Павел",
    "Елена","Анна","Мария","Ольга","Наталья",
    "James","Robert","John","William","Charles",
    "Mary","Patricia","Jennifer","Linda","Barbara"
};
static const std::vector<std::string> AUTHOR_LAST = {
    "Иванов","Петров","Сидоров","Козлов","Новиков",
    "Морозов","Волков","Соколов","Попов","Лебедев",
    "Smith","Johnson","Williams","Brown","Jones",
    "Miller","Davis","Wilson","Moore","Taylor"
};
static const std::vector<std::string> COUNTRIES = {
    "Россия","Россия","Россия","Россия",   // больше вес русских
    "США","США",
    "Великобритания","Франция","Германия","Италия",
    "Испания","Япония","Китай","Бразилия","Швеция"
};

// Шаблоны названий книг по жанрам (index 0..9 → genre_id 1..10)
static const std::vector<std::string> TITLE_PREFIXES = {
    "Тайны ","Последний ","Великий ","Тёмный ","Золотой ",
    "Потерянный ","Забытый ","Новый ","Древний ","Бесконечный "
};
static const std::vector<std::string> TITLE_NOUNS = {
    "мир","путь","город","лес","океан",
    "замок","герой","король","дракон","корабль",
    "детектив","секрет","код","след","свидетель",
    "роман","судьба","любовь","сердце","мечта"
};

static const std::vector<std::string> READER_FIRST = {
    "Алексей","Борис","Виктор","Григорий","Денис",
    "Евгений","Зоя","Ирина","Карина","Лариса",
    "Максим","Никита","Оксана","Полина","Роман",
    "Светлана","Тимур","Ульяна","Фёдор","Юлия"
};
static const std::vector<std::string> READER_LAST = {
    "Агафонов","Белов","Громов","Дроздов","Ершов",
    "Жуков","Зайцев","Киселёв","Лысов","Макаров",
    "Никитин","Орлов","Панов","Родионов","Смирнов",
    "Титов","Ушаков","Фролов","Харитонов","Цветков"
};
static const std::vector<std::string> CITIES = {
    "Москва","Санкт-Петербург","Новосибирск","Екатеринбург","Казань",
    "Нижний Новгород","Челябинск","Самара","Уфа","Ростов-на-Дону",
    "Омск","Красноярск","Воронеж","Пермь","Волгоград"
};

// ─────────────────────────────────────────────────────────────────────────────
// Вспомогательные функции
// ─────────────────────────────────────────────────────────────────────────────

static std::string makeDate(int year_base, int offset_days) {
    int total = offset_days % (365 * 10);
    int year  = year_base + total / 365;
    int doy   = total % 365;
    static const int dim[] = {31,28,31,30,31,30,31,31,30,31,30,31};
    int month = 1, day = doy + 1;
    for (int m = 0; m < 12; ++m) {
        if (day <= dim[m]) { month = m + 1; break; }
        day -= dim[m];
    }
    if (day < 1) day = 1;
    char buf[32];
    snprintf(buf, sizeof(buf), "%04d-%02d-%02d", year, month, day);
    return buf;
}

static std::string makeEmail(int id) {
    return "user" + std::to_string(id) + "@library.ru";
}

static int positiveMod(long long value, int mod) {
    int r = (int)(value % mod);
    return r < 0 ? r + mod : r;
}

// Детерминированная псевдослучайная функция.
// Нужна, чтобы seq и par создавали одинаковые данные,
// но распределение не выглядело как простое i, i+1, i+2.
static int pseudoRandom(int i, int salt, int mod) {
    long long x = 1LL * (i + 1) * 1103515245 + 12345 + 1LL * salt * 2654435761;
    x ^= (x >> 16);
    return positiveMod(x, mod);
}

// Жанры распределены не идеально равномерно: часть жанров встречается чаще.
// Это делает аналитику по топ-5 жанров содержательной.
static int chooseGenreId(int i) {
    int r = pseudoRandom(i, 17, 100);
    if (r < 22) return 1;   // Фантастика
    if (r < 38) return 2;   // Детектив
    if (r < 52) return 3;   // Роман
    if (r < 64) return 10;  // Классика
    if (r < 74) return 7;   // Наука
    if (r < 82) return 8;   // Приключения
    if (r < 88) return 5;   // История
    if (r < 93) return 6;   // Биография
    if (r < 97) return 9;   // Ужасы
    return 4;               // Поэзия
}

// В реальной библиотеке одни книги берут намного чаще других.
// Поэтому 60% выдач идут на первые 10% книг, 30% — на следующие 30%,
// остальные 10% — на оставшиеся книги.
static int chooseBookIdForBorrowing(int i, int n) {
    if (n <= 1) return 1;
    int popular = std::max(1, n / 10);
    int middle = std::max(1, n * 3 / 10);
    int r = pseudoRandom(i, 29, 100);

    if (r < 60) {
        return 1 + pseudoRandom(i, 31, popular);
    }
    if (r < 90) {
        return popular + 1 + pseudoRandom(i, 37, middle);
    }

    int restStart = popular + middle + 1;
    if (restStart >= n) return 1 + pseudoRandom(i, 41, n);
    int restCount = n - restStart + 1;
    if (restCount < 1) restCount = 1;
    return restStart + pseudoRandom(i, 43, restCount);
}

// Аналогично, часть читателей активнее остальных.
static int chooseReaderIdForBorrowing(int i, int n) {
    if (n <= 1) return 1;
    int active = std::max(1, n / 5);
    int r = pseudoRandom(i, 53, 100);

    if (r < 70) {
        return 1 + pseudoRandom(i, 59, active);
    }
    int rest = n - active;
    if (rest < 1) return 1;
    return active + 1 + pseudoRandom(i, 61, rest);
}

// ─────────────────────────────────────────────────────────────────────────────
// Генерация данных
// ─────────────────────────────────────────────────────────────────────────────

// Жанры — фиксированный справочник, не зависит от N
static std::vector<Genre> makeGenres() {
    std::vector<Genre> g;
    for (int i = 0; i < (int)GENRE_DATA.size(); ++i)
        g.push_back({ i + 1, GENRE_DATA[i].first, GENRE_DATA[i].second });
    return g;
}

LibraryData generateSequential(int n) {
    LibraryData data;
    data.genres = makeGenres();

    // Авторов в 5 раз меньше чем книг — реалистичная модель:
    // один автор написал несколько книг.
    int numAuthors = std::max(1, n / 5);

    int GA  = (int)AUTHOR_FIRST.size();
    int GL  = (int)AUTHOR_LAST.size();
    int GC  = (int)COUNTRIES.size();
    int GTP = (int)TITLE_PREFIXES.size();
    int GTN = (int)TITLE_NOUNS.size();
    int GRF = (int)READER_FIRST.size();
    int GRL = (int)READER_LAST.size();
    int GCI = (int)CITIES.size();

    data.authors.resize(numAuthors);
    data.books.resize(n);
    data.readers.resize(n);
    data.borrowings.resize(n);

    // Авторы — отдельный цикл до numAuthors
    for (int i = 0; i < numAuthors; ++i) {
        std::string aname = AUTHOR_FIRST[i % GA] + " " + AUTHOR_LAST[i % GL];
        data.authors[i] = { i + 1, aname, COUNTRIES[i % GC] };
    }

    // Книги, читатели, выдачи — цикл до n
    for (int i = 0; i < n; ++i) {
        std::string title = TITLE_PREFIXES[i % GTP] + TITLE_NOUNS[i % GTN]
                          + " №" + std::to_string(i + 1);
        data.books[i] = { i + 1, title,
                          (i % numAuthors) + 1,  // один автор → несколько книг
                          chooseGenreId(i),
                          1900 + (i % 124) };

        std::string rname = READER_FIRST[i % GRF] + " " + READER_LAST[i % GRL];
        data.readers[i] = { i + 1, rname,
                            makeEmail(i + 1),
                            CITIES[i % GCI] };

        int readerId = chooseReaderIdForBorrowing(i, n);
        int bookId   = chooseBookIdForBorrowing(i, n);
        std::string bd = makeDate(2015, i + pseudoRandom(i, 67, 90));
        std::string rd = makeDate(2015, i + 14 + pseudoRandom(i, 71, 45));
        int returned   = (pseudoRandom(i, 73, 100) < 82) ? 1 : 0;
        data.borrowings[i] = { i + 1, readerId, bookId, bd, rd, returned };
    }
    return data;
}

LibraryData generateParallel(int n, int threads) {
    LibraryData data;
    data.genres = makeGenres();

    int numAuthors = std::max(1, n / 5);

    int GA  = (int)AUTHOR_FIRST.size();
    int GL  = (int)AUTHOR_LAST.size();
    int GC  = (int)COUNTRIES.size();
    int GTP = (int)TITLE_PREFIXES.size();
    int GTN = (int)TITLE_NOUNS.size();
    int GRF = (int)READER_FIRST.size();
    int GRL = (int)READER_LAST.size();
    int GCI = (int)CITIES.size();

    data.authors.resize(numAuthors);
    data.books.resize(n);
    data.readers.resize(n);
    data.borrowings.resize(n);

    omp_set_num_threads(threads);

    // Авторы — параллельный цикл до numAuthors
    #pragma omp parallel for schedule(static)
    for (int i = 0; i < numAuthors; ++i) {
        std::string aname = AUTHOR_FIRST[i % GA] + " " + AUTHOR_LAST[i % GL];
        data.authors[i] = { i + 1, aname, COUNTRIES[i % GC] };
    }

    // Книги, читатели, выдачи — параллельный цикл до n
    #pragma omp parallel for schedule(static)
    for (int i = 0; i < n; ++i) {
        std::string title = TITLE_PREFIXES[i % GTP] + TITLE_NOUNS[i % GTN]
                          + " №" + std::to_string(i + 1);
        data.books[i] = { i + 1, title,
                          (i % numAuthors) + 1,
                          chooseGenreId(i),
                          1900 + (i % 124) };

        std::string rname = READER_FIRST[i % GRF] + " " + READER_LAST[i % GRL];
        data.readers[i] = { i + 1, rname,
                            makeEmail(i + 1),
                            CITIES[i % GCI] };

        int readerId = chooseReaderIdForBorrowing(i, n);
        int bookId   = chooseBookIdForBorrowing(i, n);
        std::string bd = makeDate(2015, i + pseudoRandom(i, 67, 90));
        std::string rd = makeDate(2015, i + 14 + pseudoRandom(i, 71, 45));
        int returned   = (pseudoRandom(i, 73, 100) < 82) ? 1 : 0;
        data.borrowings[i] = { i + 1, readerId, bookId, bd, rd, returned };
    }
    return data;
}

// ─────────────────────────────────────────────────────────────────────────────
// Работа с БД
// ─────────────────────────────────────────────────────────────────────────────

static void execSQL(sqlite3* db, const char* sql) {
    char* err = nullptr;
    if (sqlite3_exec(db, sql, nullptr, nullptr, &err) != SQLITE_OK) {
        std::string msg = err ? err : "unknown error";
        sqlite3_free(err);
        throw std::runtime_error("SQL error: " + msg);
    }
}

void createTables(sqlite3* db) {
    execSQL(db, "PRAGMA foreign_keys = ON;");

    // Справочник жанров
    execSQL(db, R"(
        CREATE TABLE IF NOT EXISTS genres (
            id          INTEGER PRIMARY KEY,
            name        TEXT NOT NULL UNIQUE,
            description TEXT
        );
    )");

    execSQL(db, R"(
        CREATE TABLE IF NOT EXISTS authors (
            id      INTEGER PRIMARY KEY,
            name    TEXT NOT NULL,
            country TEXT NOT NULL
        );
    )");

    // books теперь ссылается на genres
    execSQL(db, R"(
        CREATE TABLE IF NOT EXISTS books (
            id        INTEGER PRIMARY KEY,
            title     TEXT NOT NULL,
            author_id INTEGER NOT NULL,
            genre_id  INTEGER NOT NULL,
            year      INTEGER NOT NULL,
            FOREIGN KEY (author_id) REFERENCES authors(id),
            FOREIGN KEY (genre_id)  REFERENCES genres(id)
        );
    )");

    execSQL(db, R"(
        CREATE TABLE IF NOT EXISTS readers (
            id    INTEGER PRIMARY KEY,
            name  TEXT NOT NULL,
            email TEXT NOT NULL,
            city  TEXT NOT NULL
        );
    )");

    execSQL(db, R"(
        CREATE TABLE IF NOT EXISTS borrowings (
            id          INTEGER PRIMARY KEY,
            reader_id   INTEGER NOT NULL,
            book_id     INTEGER NOT NULL,
            borrow_date TEXT NOT NULL,
            return_date TEXT NOT NULL,
            returned    INTEGER NOT NULL,
            FOREIGN KEY (reader_id) REFERENCES readers(id),
            FOREIGN KEY (book_id)   REFERENCES books(id)
        );
    )");
}

void clearDatabase(sqlite3* db) {
    execSQL(db, "DROP TABLE IF EXISTS borrowings;");
    execSQL(db, "DROP TABLE IF EXISTS books;");
    execSQL(db, "DROP TABLE IF EXISTS authors;");
    execSQL(db, "DROP TABLE IF EXISTS readers;");
    execSQL(db, "DROP TABLE IF EXISTS genres;");
}

void insertData(sqlite3* db, const LibraryData& data) {
    // Вся вставка в одной транзакции — быстро и надёжно.
    // SQLite блокирует запись целиком, поэтому вставлять из нескольких
    // потоков одновременно бессмысленно — они будут ждать друг друга
    // и давать ошибку "database is locked". Генерация данных в памяти
    // распараллелена, а вставка — последовательная и быстрая.
    execSQL(db, "BEGIN TRANSACTION;");

    // Вспомогательная лямбда: проверяет результат prepare и бросает исключение
    auto prepareStmt = [&](const char* sql) -> sqlite3_stmt* {
        sqlite3_stmt* stmt = nullptr;
        int rc = sqlite3_prepare_v2(db, sql, -1, &stmt, nullptr);
        if (rc != SQLITE_OK) {
            execSQL(db, "ROLLBACK;");
            throw std::runtime_error(
                std::string("sqlite3_prepare_v2 failed: ") + sqlite3_errmsg(db));
        }
        return stmt;
    };

    auto stepAndCheck = [&](sqlite3_stmt* stmt, const char* table) {
        int rc = sqlite3_step(stmt);
        if (rc != SQLITE_DONE) {
            std::string err = sqlite3_errmsg(db);
            sqlite3_finalize(stmt);
            execSQL(db, "ROLLBACK;");
            throw std::runtime_error(
                std::string("INSERT into ") + table + " failed: " + err);
        }
        sqlite3_reset(stmt);
    };

    // --- genres (справочник) ---
    {
        sqlite3_stmt* stmt = prepareStmt(
            "INSERT INTO genres (id, name, description) VALUES (?, ?, ?);");
        for (const auto& g : data.genres) {
            sqlite3_bind_int (stmt, 1, g.id);
            sqlite3_bind_text(stmt, 2, g.name.c_str(),        -1, SQLITE_STATIC);
            sqlite3_bind_text(stmt, 3, g.description.c_str(), -1, SQLITE_STATIC);
            stepAndCheck(stmt, "genres");
        }
        sqlite3_finalize(stmt);
    }

    // --- authors ---
    {
        sqlite3_stmt* stmt = prepareStmt(
            "INSERT INTO authors (id, name, country) VALUES (?, ?, ?);");
        for (const auto& a : data.authors) {
            sqlite3_bind_int (stmt, 1, a.id);
            sqlite3_bind_text(stmt, 2, a.name.c_str(),    -1, SQLITE_STATIC);
            sqlite3_bind_text(stmt, 3, a.country.c_str(), -1, SQLITE_STATIC);
            stepAndCheck(stmt, "authors");
        }
        sqlite3_finalize(stmt);
    }

    // --- books ---
    {
        sqlite3_stmt* stmt = prepareStmt(
            "INSERT INTO books (id, title, author_id, genre_id, year) VALUES (?, ?, ?, ?, ?);");
        for (const auto& b : data.books) {
            sqlite3_bind_int (stmt, 1, b.id);
            sqlite3_bind_text(stmt, 2, b.title.c_str(), -1, SQLITE_STATIC);
            sqlite3_bind_int (stmt, 3, b.author_id);
            sqlite3_bind_int (stmt, 4, b.genre_id);
            sqlite3_bind_int (stmt, 5, b.year);
            stepAndCheck(stmt, "books");
        }
        sqlite3_finalize(stmt);
    }

    // --- readers ---
    {
        sqlite3_stmt* stmt = prepareStmt(
            "INSERT INTO readers (id, name, email, city) VALUES (?, ?, ?, ?);");
        for (const auto& r : data.readers) {
            sqlite3_bind_int (stmt, 1, r.id);
            sqlite3_bind_text(stmt, 2, r.name.c_str(),  -1, SQLITE_STATIC);
            sqlite3_bind_text(stmt, 3, r.email.c_str(), -1, SQLITE_STATIC);
            sqlite3_bind_text(stmt, 4, r.city.c_str(),  -1, SQLITE_STATIC);
            stepAndCheck(stmt, "readers");
        }
        sqlite3_finalize(stmt);
    }

    // --- borrowings ---
    {
        sqlite3_stmt* stmt = prepareStmt(
            "INSERT INTO borrowings (id, reader_id, book_id, borrow_date, return_date, returned)"
            " VALUES (?, ?, ?, ?, ?, ?);");
        for (const auto& bw : data.borrowings) {
            sqlite3_bind_int (stmt, 1, bw.id);
            sqlite3_bind_int (stmt, 2, bw.reader_id);
            sqlite3_bind_int (stmt, 3, bw.book_id);
            sqlite3_bind_text(stmt, 4, bw.borrow_date.c_str(), -1, SQLITE_STATIC);
            sqlite3_bind_text(stmt, 5, bw.return_date.c_str(), -1, SQLITE_STATIC);
            sqlite3_bind_int (stmt, 6, bw.returned);
            stepAndCheck(stmt, "borrowings");
        }
        sqlite3_finalize(stmt);
    }

    execSQL(db, "COMMIT;");
}


// Проверка количества строк в каждой таблице после вставки
void verifyDatabase(sqlite3* db) {
    const char* tables[] = {"genres","authors","books","readers","borrowings"};
    std::cout << "    Проверка БД (COUNT):\n";
    for (const char* tbl : tables) {
        std::string sql = std::string("SELECT COUNT(*) FROM ") + tbl + ";";
        sqlite3_stmt* stmt = nullptr;
        int cnt = 0;
        if (sqlite3_prepare_v2(db, sql.c_str(), -1, &stmt, nullptr) == SQLITE_OK) {
            if (sqlite3_step(stmt) == SQLITE_ROW)
                cnt = sqlite3_column_int(stmt, 0);
            sqlite3_finalize(stmt);
        }
        std::cout << "      " << tbl << ": " << cnt << " строк\n";
    }
}


// Аналитика: самый продуктивный автор (больше всего книг)
// Выполняется одним SQL-запросом — демонстрация возможностей JOIN + GROUP BY.
struct AuthorStat {
    int         author_id   = -1;
    std::string author_name;
    int         book_count  = 0;
};

AuthorStat loadTopAuthor(sqlite3* db) {
    AuthorStat res;
    sqlite3_stmt* stmt = nullptr;
    int rc = sqlite3_prepare_v2(db,
        "SELECT a.id, a.name, COUNT(b.id) AS cnt "
        "FROM authors a JOIN books b ON b.author_id = a.id "
        "GROUP BY a.id ORDER BY cnt DESC LIMIT 1;",
        -1, &stmt, nullptr);
    if (rc == SQLITE_OK && sqlite3_step(stmt) == SQLITE_ROW) {
        res.author_id   = sqlite3_column_int(stmt, 0);
        res.author_name = reinterpret_cast<const char*>(
                              sqlite3_column_text(stmt, 1));
        res.book_count  = sqlite3_column_int(stmt, 2);
    }
    sqlite3_finalize(stmt);
    return res;
}

// ─────────────────────────────────────────────────────────────────────────────
// Аналитика
// ─────────────────────────────────────────────────────────────────────────────

// Расширенная строка выдачи — тянем из БД всё нужное для рейтинга
struct BorrowingRow {
    int    book_id;
    int    reader_id;
    int    genre_id;
    int    book_year;    // год издания книги
    int    borrow_year;  // год выдачи
    int    returned;
};

// Загружаем данные через JOIN borrowings ↔ books
std::vector<BorrowingRow> loadBorrowings(sqlite3* db) {
    std::vector<BorrowingRow> result;
    sqlite3_stmt* stmt = nullptr;
    int rc = sqlite3_prepare_v2(db,
        "SELECT bw.reader_id, bw.book_id, b.genre_id, b.year, "
        "       CAST(substr(bw.borrow_date, 1, 4) AS INTEGER), bw.returned "
        "FROM borrowings bw JOIN books b ON bw.book_id = b.id;",
        -1, &stmt, nullptr);
    if (rc != SQLITE_OK) return result;
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        BorrowingRow row;
        row.reader_id  = sqlite3_column_int(stmt, 0);
        row.book_id    = sqlite3_column_int(stmt, 1);
        row.genre_id   = sqlite3_column_int(stmt, 2);
        row.book_year  = sqlite3_column_int(stmt, 3);
        row.borrow_year= sqlite3_column_int(stmt, 4);
        row.returned   = sqlite3_column_int(stmt, 5);
        result.push_back(row);
    }
    sqlite3_finalize(stmt);
    return result;
}

// ─────────────────────────────────────────────────────────────────────────────
// Вычислительная часть: рейтинг книги по одной выдаче
//
// Формула включает несколько арифметических операций с float —
// именно это даёт CPU-нагрузку, которую имеет смысл распараллеливать.
//
// score = base
//       × genre_weight    (разные жанры имеют разный "вес популярности")
//       × recency_factor  (чем свежее выдача, тем выше вклад)
//       × return_bonus    (возвращённые книги вносят больший вклад в рейтинг)
//       × classic_bonus   (книга старше 50 лет получает бонус как классика)
// ─────────────────────────────────────────────────────────────────────────────

// Веса жанров (genre_id 1..10)
static const double GENRE_WEIGHTS[] = {
    0.0,   // индекс 0 не используется
    1.40,  // 1 Фантастика
    1.30,  // 2 Детектив
    1.20,  // 3 Роман
    0.70,  // 4 Поэзия
    1.00,  // 5 История
    0.90,  // 6 Биография
    1.10,  // 7 Наука
    1.15,  // 8 Приключения
    0.80,  // 9 Ужасы
    1.25   // 10 Классика
};

static inline double computeScore(const BorrowingRow& bw) {
    // Базовый вклад одной выдачи
    double base = 1.0;

    // Вес жанра
    double gw = (bw.genre_id >= 1 && bw.genre_id <= 10)
                ? GENRE_WEIGHTS[bw.genre_id] : 1.0;

    // Свежесть выдачи: выдачи после 2020 года ценятся на 30% выше
    double recency = (bw.borrow_year >= 2020) ? 1.30 : 1.0;

    // Бонус за возврат: если книгу вернули — она "жива" в фонде
    double ret_bonus = bw.returned ? 1.20 : 0.85;

    // Бонус за классику: книга старше 50 лет (до 1975)
    double classic = (bw.book_year < 1975) ? 1.15 : 1.0;

    // Итоговый рейтинговый вклад — несколько умножений и ветвлений
    return base * gw * recency * ret_bonus * classic;
}

// ─────────────────────────────────────────────────────────────────────────────

struct AnalyticsResult {
    int    top_book_id        = -1;
    double top_book_score     = 0.0;
    int    most_active_reader_id  = -1;
    int    most_active_reader_cnt = 0;
    int    not_returned_count = 0;
    std::vector<std::pair<int,int>> top_genres; // (genre_id, count)
};

// ── Последовательная аналитика ───────────────────────────────────────────────
AnalyticsResult analyticsSequential(const std::vector<BorrowingRow>& bws,
                                    int num_genres) {
    if (bws.empty()) return {};

    int max_book_id = 0, max_reader_id = 0;
    for (const auto& b : bws) {
        if (b.book_id   > max_book_id)   max_book_id   = b.book_id;
        if (b.reader_id > max_reader_id) max_reader_id = b.reader_id;
    }

    // Рейтинговые очки книг (float-вычисления)
    std::vector<double> book_score (max_book_id   + 1, 0.0);
    std::vector<int>    reader_cnt (max_reader_id + 1, 0);
    std::vector<int>    genre_cnt  (num_genres    + 1, 0);
    int not_returned = 0;

    for (const auto& bw : bws) {
        book_score [bw.book_id]   += computeScore(bw);   // тяжелее чем count++
        reader_cnt [bw.reader_id]++;
        genre_cnt  [bw.genre_id]++;
        if (!bw.returned) ++not_returned;
    }

    AnalyticsResult res;
    res.not_returned_count = not_returned;

    for (int i = 1; i <= max_book_id; ++i)
        if (book_score[i] > res.top_book_score) {
            res.top_book_score = book_score[i];
            res.top_book_id    = i;
        }
    for (int i = 1; i <= max_reader_id; ++i)
        if (reader_cnt[i] > res.most_active_reader_cnt) {
            res.most_active_reader_cnt = reader_cnt[i];
            res.most_active_reader_id  = i;
        }

    std::vector<std::pair<int,int>> gv;
    for (int i = 1; i <= num_genres; ++i) gv.push_back({i, genre_cnt[i]});
    std::sort(gv.begin(), gv.end(),
              [](const auto& a, const auto& b){ return a.second > b.second; });
    res.top_genres.assign(gv.begin(), gv.begin() + std::min(5,(int)gv.size()));
    return res;
}

// ── Параллельная аналитика ───────────────────────────────────────────────────
AnalyticsResult analyticsParallel(const std::vector<BorrowingRow>& bws,
                                  int num_genres, int threads) {
    if (bws.empty()) return {};

    omp_set_num_threads(threads);

    int max_book_id = 0, max_reader_id = 0;

    #pragma omp parallel for reduction(max: max_book_id, max_reader_id)
    for (int i = 0; i < (int)bws.size(); ++i) {
        if (bws[i].book_id   > max_book_id)   max_book_id   = bws[i].book_id;
        if (bws[i].reader_id > max_reader_id) max_reader_id = bws[i].reader_id;
    }

    std::vector<double> book_score (max_book_id   + 1, 0.0);
    std::vector<int>    reader_cnt (max_reader_id + 1, 0);
    std::vector<int>    genre_cnt  (num_genres    + 1, 0);
    int not_returned = 0;

    int n = (int)bws.size();

    // Каждый поток ведёт локальные массивы — без гонок данных.
    // computeScore() содержит float-арифметику: умножение, ветвления —
    // это и есть вычислительная нагрузка, которую делят между собой потоки.
    #pragma omp parallel
    {
        std::vector<double> lb(max_book_id   + 1, 0.0);
        std::vector<int>    lr(max_reader_id + 1, 0);
        std::vector<int>    lg(num_genres    + 1, 0);
        int lnr = 0;

        #pragma omp for schedule(static)
        for (int i = 0; i < n; ++i) {
            lb[bws[i].book_id]   += computeScore(bws[i]);
            lr[bws[i].reader_id]++;
            lg[bws[i].genre_id]++;
            if (!bws[i].returned) ++lnr;
        }

        // Слияние локальных результатов в глобальные — один раз на поток
        #pragma omp critical
        {
            for (int i = 0; i <= max_book_id;   ++i) book_score[i] += lb[i];
            for (int i = 0; i <= max_reader_id; ++i) reader_cnt[i] += lr[i];
            for (int i = 0; i <= num_genres;    ++i) genre_cnt[i]  += lg[i];
            not_returned += lnr;
        }
    }

    AnalyticsResult res;
    res.not_returned_count = not_returned;

    for (int i = 1; i <= max_book_id; ++i)
        if (book_score[i] > res.top_book_score) {
            res.top_book_score = book_score[i];
            res.top_book_id    = i;
        }
    for (int i = 1; i <= max_reader_id; ++i)
        if (reader_cnt[i] > res.most_active_reader_cnt) {
            res.most_active_reader_cnt = reader_cnt[i];
            res.most_active_reader_id  = i;
        }

    std::vector<std::pair<int,int>> gv;
    for (int i = 1; i <= num_genres; ++i) gv.push_back({i, genre_cnt[i]});
    std::sort(gv.begin(), gv.end(),
              [](const auto& a, const auto& b){ return a.second > b.second; });
    res.top_genres.assign(gv.begin(), gv.begin() + std::min(5,(int)gv.size()));
    return res;
}

// ─────────────────────────────────────────────────────────────────────────────
// Утилиты замера времени и вывода
// ─────────────────────────────────────────────────────────────────────────────

using Clock = std::chrono::high_resolution_clock;

double elapsed_ms(Clock::time_point t0) {
    return std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
}

void printResult(const AnalyticsResult& r,
                 const std::vector<Genre>& genres) {
    std::cout << "  Книга с макс. рейтингом:  id=" << r.top_book_id
              << " (score=" << r.top_book_score << ")\n";
    std::cout << "  Самый активный читатель:  id=" << r.most_active_reader_id
              << " (" << r.most_active_reader_cnt << " выдач)\n";
    std::cout << "  Невозвращённых книг:      " << r.not_returned_count << "\n";
    std::cout << "  Топ-5 жанров по выдачам:\n";
    int rank = 1;
    for (const auto& [gid, cnt] : r.top_genres) {
        std::string gname = (gid >= 1 && gid <= (int)genres.size())
                            ? genres[gid - 1].name : "?";
        std::cout << "    " << rank++ << ". " << gname
                  << " — " << cnt << " выдач\n";
    }
}

// ─────────────────────────────────────────────────────────────────────────────
// main
// ─────────────────────────────────────────────────────────────────────────────

void printUsage(const char* prog) {
    std::cerr << "Использование:\n"
              << "  " << prog << " seq <N>\n"
              << "  " << prog << " par <N> <threads>\n"
              << "Пример:\n"
              << "  " << prog << " seq 100000\n"
              << "  " << prog << " par 100000 4\n";
}

int main(int argc, char* argv[]) {
    if (argc < 3) { printUsage(argv[0]); return 1; }

    std::string mode = argv[1];
    int N = std::stoi(argv[2]);
    int T = 1;
    bool parallel = false;

    if (mode == "par") {
        if (argc < 4) { printUsage(argv[0]); return 1; }
        T = std::stoi(argv[3]);
        parallel = true;
    } else if (mode != "seq") {
        printUsage(argv[0]); return 1;
    }

    std::cout << "======================================\n";
    std::cout << "  БД \"Библиотека\"  N=" << N
              << "  режим=" << mode;
    if (parallel) std::cout << "  потоков=" << T;
    std::cout << "\n======================================\n";

    // Открываем БД
    sqlite3* db = nullptr;
    if (sqlite3_open("library.db", &db) != SQLITE_OK) {
        std::cerr << "Не удалось открыть БД: " << sqlite3_errmsg(db) << "\n";
        return 1;
    }
    sqlite3_exec(db, "PRAGMA journal_mode=WAL;", nullptr, nullptr, nullptr);

    clearDatabase(db);
    createTables(db);

    // ── 1. Генерация ──────────────────────────────────────────────────────
    std::cout << "\n[1] Генерация данных в памяти...\n";
    auto t0 = Clock::now();

    LibraryData data = parallel ? generateParallel(N, T)
                                : generateSequential(N);
    double gen_ms = elapsed_ms(t0);
    std::cout << "    Авторов: " << data.authors.size()
              << "  Книг: " << data.books.size()
              << "  Читателей: " << data.readers.size()
              << "  Выдач: " << data.borrowings.size() << "\n";
    std::cout << "    Итого записей: "
              << data.genres.size() + data.authors.size()
               + data.books.size() + data.readers.size()
               + data.borrowings.size() << "\n";
    std::cout << "    Время генерации:       " << gen_ms << " мс\n";

    // ── 2. Вставка в БД ───────────────────────────────────────────────────
    std::cout << "\n[2] Вставка в SQLite (одна транзакция)...\n";
    t0 = Clock::now();
    insertData(db, data);
    double ins_ms = elapsed_ms(t0);
    std::cout << "    Время вставки:         " << ins_ms << " мс\n";
    std::cout << "    Итого (gen + ins):     " << gen_ms + ins_ms << " мс\n";
    verifyDatabase(db);

    // ── 3. Загрузка для аналитики ─────────────────────────────────────────
    std::cout << "\n[3] Загрузка выдач из БД...\n";
    t0 = Clock::now();
    auto bws = loadBorrowings(db);
    std::cout << "    Загружено строк:       " << bws.size()
              << "  (" << elapsed_ms(t0) << " мс)\n";

    // Самый продуктивный автор (SQL GROUP BY + JOIN)
    auto top_author = loadTopAuthor(db);
    std::cout << "    Самый продуктивный автор: "
              << top_author.author_name
              << " (id=" << top_author.author_id
              << ", книг=" << top_author.book_count << ")\n";

    int ng = (int)data.genres.size();

    // ── 4. Аналитика последовательно ──────────────────────────────────────
    std::cout << "\n[4] Аналитика последовательно...\n";
    t0 = Clock::now();
    auto res_seq = analyticsSequential(bws, ng);
    double ana_seq_ms = elapsed_ms(t0);
    std::cout << "    Время: " << ana_seq_ms << " мс\n";
    printResult(res_seq, data.genres);

    // ── 5. Аналитика параллельно ──────────────────────────────────────────
    std::cout << "\n[5] Аналитика параллельно (" << T << " потоков)...\n";
    t0 = Clock::now();
    auto res_par = analyticsParallel(bws, ng, T);
    double ana_par_ms = elapsed_ms(t0);
    std::cout << "    Время: " << ana_par_ms << " мс\n";
    printResult(res_par, data.genres);

    // ── Итог ──────────────────────────────────────────────────────────────
    // Запускаем seq-генерацию для честного сравнения если режим par
    double gen_seq_ms = gen_ms;
    if (parallel) {
        auto t_ref = Clock::now();
        generateSequential(N);
        gen_seq_ms = elapsed_ms(t_ref);
    }

    std::cout << "\n======================================\n";
    std::cout << "  ИТОГ\n";
    std::cout << "--------------------------------------\n";
    std::cout << "  Генерация (" << mode << "):   " << gen_ms << " мс\n";
    if (parallel) {
        std::cout << "  Генерация (seq ref): " << gen_seq_ms << " мс\n";
        if (gen_ms > 0.001)
            std::cout << "  Ускорение генерации: x"
                      << gen_seq_ms / gen_ms << "\n";
    }
    std::cout << "  Вставка в БД:        " << ins_ms     << " мс\n";
    std::cout << "  Аналитика seq:       " << ana_seq_ms << " мс\n";
    std::cout << "  Аналитика par(" << T << "):   " << ana_par_ms << " мс\n";
    if (ana_par_ms > 0.001)
        std::cout << "  Ускорение аналитики: x"
                  << ana_seq_ms / ana_par_ms << "\n";
    std::cout << "======================================\n";

    sqlite3_close(db);
    return 0;
}
