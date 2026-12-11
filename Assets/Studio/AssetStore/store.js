"use strict";

const byId = id => document.getElementById(id);
const bridge = window.webkit?.messageHandlers?.assetStore;
const english = {
  "Asset Store, главная": "Asset Store home",
  "Разделы магазина": "Store sections",
  "Главная": "Home",
  "Каталог": "Catalog",
  "Мои ассеты": "My Assets",
  "Поиск": "Search",
  "Поиск ассетов": "Search assets",
  "Категории": "Categories",
  "Весь каталог": "Full Catalog",
  "Категория": "Category",
  "Сортировка": "Sort",
  "По умолчанию": "Default",
  "По названию": "Name",
  "По числу ресурсов": "Asset Count",
  "Обновить пакеты": "Refresh Packages",
  "Папка пакетов": "Packages Folder",
  "Назад": "Back",
  "Галерея пакета": "Package Gallery",
  "Данные пакета": "Package Details",
  "Разделы пакета": "Package Sections",
  "Обзор": "Overview",
  "Содержимое": "Contents",
  "Издатель": "Publisher",
  "О пакете": "About This Pack",
  "Файлы пакета": "Package Files",
  "Найти файл": "Find a File",
  "Поиск по файлам пакета": "Search Package Files",
  "Текущая версия": "Current Version",
  "Об издателе": "About the Publisher",
  "Ещё от издателя": "More from This Publisher",
  "Пакет загружается…": "Loading package…",
  "Пакет не найден.": "Package not found.",
  "В комплекте Studio": "Bundled with Studio",
  "Локальная библиотека": "Local Library",
  "Размер": "Size",
  "Форматы": "Formats",
  "Превью пакета": "Package Preview",
  "Показать изображение": "Show Image",
  "Подготовка списка файлов…": "Loading package files…",
  "Файлов": "Files",
  "Показано": "Showing",
  "из": "of",
  "Файлы не найдены.": "No files found.",
  "Файлы в корне": "Root Files",
  "КБ": "KB",
  "МБ": "MB",
  "Табурет": "Bar Stool",
  "Настенный фонарь": "Wall Lantern",
  "Сад": "Garden",
  "Двор": "Courtyard",
  "PNG для фонов сцен и полноэкранных иллюстраций.": "PNG images for scene backgrounds and full-screen illustrations.",
  "PNG с прозрачным фоном для диалогов и 2D-карт.": "Transparent PNG images for dialogue scenes and 2D maps.",
  "Все позы имеют холст 256 × 256 с прозрачным фоном и общей нижней точкой привязки.": "All poses use a transparent 256 × 256 canvas with a shared bottom anchor.",
  "Файлы .furniture описывают предметы и ссылаются на PNG с их ракурсами.": ".furniture files describe props and reference their PNG views.",
  "Каждый атлас Tiled (.tsj) поставляется со своим изображением PNG.": "Each Tiled atlas (.tsj) comes with its own PNG image.",
  "Тайлы": "Tiles",
  "Шрифты": "Fonts",
  "Аудио": "Audio",
  "Шаблоны": "Templates",
  "Инструменты": "Tools",
  "Эффекты": "Effects",
  "Фоны": "Backgrounds",
  "Спрайты": "Sprites",
  "Позы и эмоции": "Poses and Expressions",
  "Портреты для новеллы": "Visual Novel Portraits",
  "Квадратные PNG с прозрачным фоном для диалогов и аватаров.": "Square transparent PNGs for dialogue portraits and avatars.",
  "Мебель и декор": "Furniture and Decor",
  "Пакет ресурсов": "Asset Pack",
  "В проекте": "In Project",
  "Бесплатно": "Free",
  "Локальный пакет": "Local Pack",
  "Найдено:": "Results:",
  "Здесь появятся пакеты, импортированные в текущий проект.": "Packs imported into this project appear here.",
  "Подходящих пакетов пока нет.": "No matching packs.",
  "Версия": "Version",
  "Лицензия": "License",
  "Ресурсов": "Assets",
  "Показать в ассетах": "Show in Assets",
  "Создать новеллу": "Create Novel",
  "Настроить Steam": "Configure Steam",
  "Настроить достижения": "Configure Achievements",
  "Достижения": "Achievements",
  "Игровые достижения для интеракций, новелл, Canvas и Lua.": "Game achievements for interactions, novels, Canvas, and Lua.",
  "Публикация в Steam": "Steam Publishing",
  "Экспорт SteamPipe, правила Steam Cloud и настройка достижений проекта.": "SteamPipe export, Steam Cloud rules, and project achievement settings.",
  "Импортировать в проект": "Import into Project",
  "Обновить пакет": "Update Package",
  "Импорт доступен в C-Novel Studio.": "Import is available in C-Novel Studio.",
  "Все категории": "All Categories",
};
let language;
const t = source => {
  if (language === "ru") return source;
  const catalog = storeLocales[language];
  if (catalog && Object.hasOwn(catalog, source)) return catalog[source];
  return Object.hasOwn(english, source) ? english[source] : source;
};
const categories = [
  ["2d", "2D"], ["tiles", "Тайлы"], ["fonts", "Шрифты"], ["3d", "3D"], ["audio", "Аудио"],
  ["templates", "Шаблоны"], ["tools", "Инструменты"], ["vfx", "Эффекты"],
];
let packages = [];
let view = location.hash ? "catalog" : "home";
let selected = assetRoute();
let message = "";
let section = "overview";
let galleryIndex = 0;
let listScroll = 0;
let liveCatalog = false;
let requestedDetails = "";
let packageDetails = null;

const search = byId("search");
const category = byId("category");
const sort = byId("sort");
const fileSearch = byId("file-search");
const sectionButtons = Array.from(document.querySelectorAll("[data-section]"));
const localizedText = Array.from(document.querySelectorAll("[data-localize]"), element => [element, element.textContent]);
const localizedAttributes = [["label", "aria-label"], ["placeholder", "placeholder"]].flatMap(([key, attribute]) =>
  Array.from(document.querySelectorAll(`[data-localize-${key}]`), element => [element, attribute, element.getAttribute(attribute)]));

function setLanguage(next) {
  if (next === language) return;
  language = next;
  document.documentElement.lang = next;
  for (const [element, source] of localizedText) element.textContent = t(source);
  for (const [element, attribute, source] of localizedAttributes) element.setAttribute(attribute, t(source));
  renderCategories();
}

function packageKey(pack) {
  return pack.publisher + "/" + pack.id + "@" + pack.version;
}

function packageAddress(pack) {
  return pack.publisher + "/" + pack.id;
}

function assetRoute() {
  return location.hash.startsWith("#asset/") ? location.hash.slice("#asset/".length) : "";
}

function selectedPackage() {
  return packages.find(pack => packageAddress(pack) === selected);
}

function inProject(pack) {
  return pack.state === "imported" || pack.state === "update";
}

function entryCategory(pack) {
  if (pack.novel) return "templates";
  if (pack.steam || pack.achievements) return "tools";
  if (pack.tiles) return "tiles";
  if (pack.fonts) return "fonts";
  return "2d";
}

function labelFor(pack) {
  return t(categories.find(([key]) => key === entryCategory(pack))?.[1] || "Пакет ресурсов");
}

function makeElement(tag, className, value) {
  const element = document.createElement(tag);
  element.className = className;
  if (value) element.textContent = value;
  return element;
}

function request(action, key = "") {
  bridge?.postMessage({ action, key });
}

function navigate(next, filter = "", query = "") {
  view = next;
  category.value = filter;
  search.value = query;
  sort.selectedIndex = 0;
  if (selected) {
    history.pushState(null, "", location.href.split("#")[0]);
    syncRoute();
  } else render();
  window.scrollTo(0, 0);
}

function syncRoute() {
  const next = assetRoute();
  if (next === selected) return;
  if (next && !selected) listScroll = window.scrollY;
  selected = next;
  section = "overview";
  galleryIndex = 0;
  fileSearch.value = "";
  message = "";
  requestedDetails = "";
  packageDetails = null;
  render();
  window.scrollTo(0, selected ? 0 : listScroll);
  if (!byId("detail-title").closest("[hidden]")) byId("detail-title").focus({ preventScroll: true });
}

function card(pack) {
  const link = makeElement("a", "card");
  link.href = "#asset/" + packageAddress(pack);
  const cover = makeElement("span", "cover");
  if (pack.preview) {
    const img = makeElement("img");
    img.src = pack.preview;
    img.alt = "";
    cover.append(img);
  }
  const copy = makeElement("span", "card-copy");
  copy.append(makeElement("span", "meta", labelFor(pack)),
    makeElement("strong", "", t(pack.title)),
    makeElement("span", "publisher", pack.publisher),
    makeElement("span", "price", t(inProject(pack) ? "В проекте" : pack.bundled ? "Бесплатно" : "Локальный пакет")));
  link.append(cover, copy);
  link.addEventListener("click", event => {
    if (event.button !== 0 || event.metaKey || event.ctrlKey || event.shiftKey || event.altKey) return;
    event.preventDefault();
    history.pushState({ storeBack: true }, "", link.href);
    syncRoute();
  });
  return link;
}

function render() {
  const home = view === "home";
  byId("home").hidden = !home || !!selected;
  byId("results").hidden = !!selected;
  byId("detail").hidden = !selected;
  byId("filters").hidden = home;
  byId("all-assets").hidden = !home;
  document.querySelectorAll(".toolbar nav [data-view]").forEach(button => {
    if (button.dataset.view === (selected ? "catalog" : view)) button.setAttribute("aria-current", "page");
    else button.removeAttribute("aria-current");
  });
  if (selected) {
    renderDetail();
    return;
  }
  document.title = "Asset Store · C-Novel Studio";
  byId("results-title").textContent = t(view === "library" ? "Мои ассеты" : "Каталог");
  const query = search.value.trim().toLocaleLowerCase(language);
  const activePackages = packages.filter(pack => {
    const type = entryCategory(pack);
    const matchesCategory = !category.value || category.value === type || (category.value === "2d" && type === "tiles");
    return matchesCategory &&
      (view !== "library" || inProject(pack)) &&
      [pack.title, t(pack.title), pack.publisher, pack.description, labelFor(pack)].join(" ").toLocaleLowerCase(language).includes(query);
  });
  if (sort.value === "title") activePackages.sort((a, b) => a.title.localeCompare(b.title, language));
  if (sort.value === "size") activePackages.sort((a, b) => b.count - a.count);
  byId("cards").replaceChildren(...activePackages.map(card));
  byId("results-note").textContent = t("Найдено:") + " " + activePackages.length;
  byId("empty").hidden = activePackages.length > 0;
  byId("empty").textContent = t(view === "library" && !packages.some(inProject)
    ? "Здесь появятся пакеты, импортированные в текущий проект."
    : "Подходящих пакетов пока нет.");
}

function renderDetail() {
  const pack = selectedPackage();
  byId("detail-page").hidden = !pack;
  const missing = byId("detail-missing");
  missing.hidden = !!pack;
  if (!pack) {
    missing.textContent = t(bridge && !liveCatalog ? "Пакет загружается…" : "Пакет не найден.");
    return;
  }
  const key = packageKey(pack);
  const details = packageDetails?.key === key ? packageDetails : null;
  const preview = details?.preview || pack.preview;
  renderGallery(preview ? [[t("Превью пакета"), preview]] : []);

  byId("detail-title").textContent = t(pack.title);
  document.title = t(pack.title) + " · Asset Store";
  byId("detail-category").textContent = labelFor(pack);
  byId("detail-publisher").textContent = pack.publisher;
  byId("detail-source").textContent = t(pack.bundled ? "В комплекте Studio" : "Локальная библиотека");
  byId("detail-price").textContent = t(pack.bundled ? "Бесплатно" : "Локальный пакет");
  byId("detail-description").textContent = pack.description;
  byId("version-number").textContent = pack.version;
  byId("publisher-name").textContent = pack.publisher;
  byId("publisher-license").textContent = t("Лицензия") + " · " + pack.license;

  const specs = [["Версия", pack.version], ["Лицензия", pack.license], ["Ресурсов", pack.count.toLocaleString(language)]];
  if (details) {
    const megabytes = details.bytes >= 1024 * 1024;
    const size = details.bytes / (megabytes ? 1024 * 1024 : 1024);
    specs.push(["Размер", size.toLocaleString(language, { maximumFractionDigits: 1 }) + " " + t(megabytes ? "МБ" : "КБ")]);
    if (details.formats.length) specs.push(["Форматы", details.formats.join(", ")]);
  }
  byId("detail-specs").replaceChildren(...specs.map(([label, value]) => {
    const row = makeElement("div", "");
    row.append(makeElement("dt", "", t(label)), makeElement("dd", "", value));
    return row;
  }));
  const action = byId("detail-action");
  const canUpdate = pack.state === "update";
  const canCreate = pack.novel && inProject(pack);
  const canConfigure = (pack.steam || pack.achievements) && pack.state === "imported";
  action.hidden = !bridge || (pack.state !== "available" && !inProject(pack));
  if (canUpdate) {
    action.textContent = t("Обновить пакет");
    action.dataset.action = "import";
  } else if (canCreate) {
    action.textContent = t("Создать новеллу");
    action.dataset.action = "create-novel";
  } else if (canConfigure) {
    action.textContent = t(pack.steam ? "Настроить Steam" : "Настроить достижения");
    action.dataset.action = pack.steam ? "configure-steam" : "configure-achievements";
  } else {
    const imported = pack.state === "imported";
    action.textContent = t(imported ? "Показать в ассетах" : "Импортировать в проект");
    action.dataset.action = imported ? "reveal" : "import";
  }
  const secondary = byId("detail-reveal");
  secondary.hidden = !bridge || !(canUpdate || canCreate || canConfigure);
  secondary.textContent = t(canUpdate && canCreate ? "Создать новеллу" : "Показать в ассетах");
  secondary.dataset.action = canUpdate && canCreate ? "create-novel" : "reveal";
  byId("detail-status").textContent = message || pack.status || (!bridge ? t("Импорт доступен в C-Novel Studio.") : "");

  const related = packages.filter(other => other.publisher === pack.publisher && other.id !== pack.id).slice(0, 4);
  byId("related").hidden = !related.length;
  byId("related-cards").replaceChildren(...related.map(card));
  renderSection();
  if (bridge && liveCatalog && !details && requestedDetails !== key) {
    requestedDetails = key;
    request("details", key);
  }
}

function renderGallery(slides) {
  const strip = byId("gallery-strip");
  const display = byId("detail-image");
  if (!slides[galleryIndex]) galleryIndex = 0;
  const displaySlide = () => {
    const slide = slides[galleryIndex];
    display.hidden = !slide;
    if (slide) {
      display.src = slide[1];
      display.alt = slide[0];
    } else display.removeAttribute("src");
    byId("gallery-caption").textContent = slide?.[0] || "";
    Array.from(strip.children).forEach((button, index) => {
      button.setAttribute("aria-pressed", String(index === galleryIndex));
    });
  };
  strip.hidden = slides.length < 2;
  strip.replaceChildren(...slides.map(([label, src], index) => {
    const button = makeElement("button", "");
    button.type = "button";
    button.setAttribute("aria-label", t("Показать изображение") + " · " + label);
    const image = makeElement("img", "");
    image.alt = "";
    image.src = src;
    button.append(image);
    button.addEventListener("click", () => { galleryIndex = index; displaySlide(); });
    return button;
  }));
  displaySlide();
}

function renderSection() {
  for (const button of sectionButtons) {
    const active = button.dataset.section === section;
    button.setAttribute("aria-pressed", String(active));
    byId("section-" + button.dataset.section).hidden = !active;
  }
  if (section === "files") renderFiles();
}

function renderFiles() {
  const pack = selectedPackage();
  if (!pack) return;
  const details = packageDetails?.key === packageKey(pack) ? packageDetails : null;
  const files = details?.files || [];
  const query = fileSearch.value.trim().toLocaleLowerCase(language);
  const matches = files.filter(path => path.toLocaleLowerCase(language).includes(query));
  const groups = new Map();
  for (const path of matches) {
    const firstSlash = path.indexOf("/");
    const group = firstSlash < 0 ? t("Файлы в корне") : path.slice(0, firstSlash);
    if (!groups.has(group)) groups.set(group, []);
    groups.get(group).push(firstSlash < 0 ? path : path.slice(firstSlash + 1));
  }
  fileSearch.disabled = !files.length;
  if (details) {
    const count = details.fileCount.toLocaleString(language);
    byId("file-summary").textContent = query
      ? [t("Показано"), matches.length.toLocaleString(language), t("из"), count].join(" ")
      : t("Файлов") + " · " + count;
  } else {
    byId("file-summary").textContent = t("Подготовка списка файлов…");
  }
  const rows = [...groups].map(([group, entries]) => {
    const row = makeElement("details", "");
    row.open = !!query || groups.size === 1;
    const list = makeElement("ul", "");
    for (const name of entries) list.append(makeElement("li", "", name));
    row.append(makeElement("summary", "", group + " · " + entries.length.toLocaleString(language)), list);
    return row;
  });
  if (!matches.length && details) rows.push(makeElement("p", "", t("Файлы не найдены.")));
  byId("file-groups").replaceChildren(...rows);
}

function renderCategories() {
  const filter = category.value;
  category.replaceChildren(new Option(t("Все категории"), ""));
  const buttons = categories.map(([key, title]) => {
    category.add(new Option(t(title), key));
    const button = makeElement("button", "category", t(title));
    button.type = "button";
    button.addEventListener("click", () => navigate("catalog", key));
    return button;
  });
  byId("categories").replaceChildren(...buttons);
  category.value = filter;
}

document.querySelectorAll("[data-view]").forEach(button => {
  button.addEventListener("click", () => navigate(button.dataset.view));
});
document.querySelectorAll("[data-action]").forEach(button => {
  button.addEventListener("click", () => {
    if (button.dataset.action === "refresh") {
      requestedDetails = "";
      packageDetails = null;
    }
    request(button.dataset.action);
  });
});
byId("detail-action").addEventListener("click", event => {
  const pack = selectedPackage();
  if (pack) request(event.currentTarget.dataset.action, packageKey(pack));
});
byId("detail-reveal").addEventListener("click", event => {
  const pack = selectedPackage();
  if (pack) request(event.currentTarget.dataset.action, packageKey(pack));
});
byId("detail-back").addEventListener("click", () => {
  if (history.state?.storeBack) history.back();
  else navigate("catalog");
});
for (const button of sectionButtons) {
  button.addEventListener("click", () => { section = button.dataset.section; renderSection(); });
}
window.addEventListener("popstate", syncRoute);
window.addEventListener("hashchange", syncRoute);
search.addEventListener("input", () => {
  if (selected) {
    navigate("catalog", "", search.value);
    return;
  }
  if (view === "home" && search.value.trim()) view = "catalog";
  render();
});
category.addEventListener("change", render);
sort.addEventListener("change", render);
fileSearch.addEventListener("input", renderFiles);
byId("studio-tools").hidden = !bridge;

window.cnovelsStore = {
  present(data) {
    if (data.details) {
      const pack = selectedPackage();
      if (pack && data.details.key === packageKey(pack)) {
        packageDetails = data.details;
        renderDetail();
      }
      return;
    }
    packages = data.packages;
    liveCatalog = true;
    if (data.language) setLanguage(data.language);
    byId("folder").hidden = !data.localLibrary;
    byId("notice").hidden = !data.notice && !data.errors.length;
    byId("notice").textContent = data.notice || data.errors.join("\n");
    const pack = selectedPackage();
    message = pack && data.messageKey === packageKey(pack) ? data.message : "";
    if (data.showTiles) navigate("catalog", "tiles");
    else render();
  },
};

setLanguage(document.documentElement.lang || "en");
render();
request("ready");
