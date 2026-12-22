-- Демонстрационная учебная база «Библиотека».
-- Все данные синтетические. Даты относятся к 2026 году.
-- Скрипт выполняется приложением командой `safesql init-demo`
-- (или вручную: sqlite3 data/library.db < examples/library.sql).

PRAGMA foreign_keys = ON;

BEGIN;

DROP TABLE IF EXISTS loans;
DROP TABLE IF EXISTS books;
DROP TABLE IF EXISTS members;
DROP TABLE IF EXISTS authors;

CREATE TABLE authors (
    id      INTEGER PRIMARY KEY,
    name    TEXT NOT NULL,
    country TEXT NOT NULL
);

CREATE TABLE books (
    id               INTEGER PRIMARY KEY,
    title            TEXT NOT NULL,
    author_id        INTEGER NOT NULL REFERENCES authors(id),
    genre            TEXT NOT NULL,
    year             INTEGER NOT NULL,
    pages            INTEGER NOT NULL,
    copies_total     INTEGER NOT NULL,
    copies_available INTEGER NOT NULL,
    CHECK (copies_available >= 0 AND copies_available <= copies_total)
);

CREATE TABLE members (
    id          INTEGER PRIMARY KEY,
    full_name   TEXT NOT NULL,
    group_name  TEXT NOT NULL,
    joined_year INTEGER NOT NULL
);

CREATE TABLE loans (
    id          INTEGER PRIMARY KEY,
    book_id     INTEGER NOT NULL REFERENCES books(id),
    member_id   INTEGER NOT NULL REFERENCES members(id),
    loan_date   TEXT NOT NULL,
    return_date TEXT,
    status      TEXT NOT NULL CHECK (status IN ('returned', 'active', 'overdue')),
    CHECK (return_date IS NULL OR return_date >= loan_date)
);

CREATE INDEX idx_books_author ON books(author_id);
CREATE INDEX idx_loans_book ON loans(book_id);
CREATE INDEX idx_loans_member ON loans(member_id);
CREATE INDEX idx_loans_date ON loans(loan_date);

INSERT INTO authors (id, name, country) VALUES
    (1, 'Лев Толстой', 'Россия'),
    (2, 'Михаил Булгаков', 'Россия'),
    (3, 'Джордж Оруэлл', 'Великобритания'),
    (4, 'Джоан Роулинг', 'Великобритания'),
    (5, 'Станислав Лем', 'Польша'),
    (6, 'Фрэнк Герберт', 'США'),
    (7, 'Иван Тургенев', 'Россия'),
    (8, 'Аркадий и Борис Стругацкие', 'Россия'),
    (9, 'Фёдор Достоевский', 'Россия');

INSERT INTO books (id, title, author_id, genre, year, pages, copies_total, copies_available) VALUES
    (1,  'Война и мир', 1, 'классика', 1869, 1225, 4, 2),
    (2,  'Анна Каренина', 1, 'классика', 1878, 864, 3, 3),
    (3,  'Мастер и Маргарита', 2, 'фантастика', 1967, 480, 5, 1),
    (4,  'Собачье сердце', 2, 'фантастика', 1925, 160, 2, 2),
    (5,  '1984', 3, 'антиутопия', 1949, 328, 4, 0),
    (6,  'Скотный двор', 3, 'антиутопия', 1945, 112, 2, 1),
    (7,  'Гарри Поттер и философский камень', 4, 'фэнтези', 1997, 332, 6, 3),
    (8,  'Гарри Поттер и Тайная комната', 4, 'фэнтези', 1998, 352, 4, 4),
    (9,  'Солярис', 5, 'фантастика', 1961, 224, 3, 2),
    (10, 'Дюна', 6, 'фантастика', 1965, 412, 3, 1),
    (11, 'Отцы и дети', 7, 'классика', 1862, 288, 2, 2),
    (12, 'Понедельник начинается в субботу', 8, 'фантастика', 1965, 256, 2, 1),
    (13, 'Трудно быть богом', 8, 'фантастика', 1964, 192, 2, 2),
    (14, 'Гарри Поттер и узник Азкабана', 4, 'фэнтези', 1999, 448, 5, 5),
    (15, 'Преступление и наказание', 9, 'классика', 1866, 672, 3, 3);

INSERT INTO members (id, full_name, group_name, joined_year) VALUES
    (1, 'Иванов Иван', 'ПМИ-301', 2023),
    (2, 'Петрова Анна', 'ПМИ-301', 2023),
    (3, 'Сидоров Пётр', 'ММ-202', 2024),
    (4, 'Кузнецова Мария', 'ПМИ-302', 2024),
    (5, 'Смирнов Алексей', 'ФИЗ-101', 2025),
    (6, 'Волкова Ольга', 'ММ-202', 2023);

INSERT INTO loans (id, book_id, member_id, loan_date, return_date, status) VALUES
    -- март 2026: основная часть демонстрационных запросов
    (1,  1, 1, '2026-03-02', '2026-03-16', 'returned'),
    (2,  3, 2, '2026-03-05', '2026-03-19', 'returned'),
    (3,  3, 3, '2026-03-10', NULL,          'active'),
    (4,  5, 1, '2026-03-12', '2026-03-26', 'returned'),
    (5,  7, 4, '2026-03-14', '2026-03-28', 'returned'),
    (6,  3, 5, '2026-03-15', '2026-03-29', 'returned'),
    (7,  9, 2, '2026-03-18', NULL,          'active'),
    (8,  10, 6, '2026-03-20', NULL,         'overdue'),
    (9,  1, 3, '2026-03-22', NULL,          'active'),
    (10, 3, 6, '2026-03-06', '2026-03-20', 'returned'),
    (11, 7, 2, '2026-03-08', '2026-03-22', 'returned'),
    -- февраль 2026
    (12, 1, 2, '2026-02-03', '2026-02-17', 'returned'),
    (13, 5, 4, '2026-02-10', '2026-02-24', 'returned'),
    (14, 3, 1, '2026-02-14', '2026-02-28', 'returned'),
    (15, 7, 6, '2026-02-20', '2026-03-06', 'returned'),
    (25, 13, 6, '2026-02-25', '2026-03-11', 'returned'),
    (27, 8, 5, '2026-02-27', '2026-03-13', 'returned'),
    -- январь 2026
    (16, 1, 5, '2026-01-10', '2026-01-24', 'returned'),
    (17, 9, 3, '2026-01-15', '2026-01-29', 'returned'),
    (18, 3, 4, '2026-01-20', '2026-02-03', 'returned'),
    (19, 10, 2, '2026-01-25', NULL,         'overdue'),
    (26, 11, 2, '2026-01-05', '2026-01-19', 'returned'),
    -- апрель 2026: активные и просроченные выдачи
    (20, 4, 1, '2026-04-01', NULL,          'active'),
    (21, 12, 5, '2026-04-02', NULL,         'active'),
    (22, 6, 3, '2026-04-03', NULL,          'overdue'),
    (23, 2, 4, '2026-04-04', '2026-04-18', 'returned'),
    (24, 14, 1, '2026-04-05', NULL,         'active'),
    (28, 7, 1, '2026-04-06', NULL,          'active'),
    (29, 9, 6, '2026-04-07', NULL,          'active'),
    (30, 1, 6, '2026-04-08', NULL,          'active');

COMMIT;
