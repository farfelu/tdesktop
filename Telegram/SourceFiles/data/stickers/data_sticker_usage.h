#pragma once

#include <algorithm>
#include <vector>

class DocumentData;

namespace Data {

struct StickerUsage {
	struct Entry {
		DocumentData *document = nullptr;
		int count = 0;
	};
	struct Sections {
		std::vector<DocumentData*> popular;
		std::vector<DocumentData*> recent;
	};

	std::vector<Entry> entries;

	[[nodiscard]] int count(DocumentData *document) const {
		const auto i = std::ranges::find(entries, document, &Entry::document);
		return (i != entries.end()) ? i->count : 0;
	}

	void increment(DocumentData *document) {
		const auto i = std::ranges::find(entries, document, &Entry::document);
		if (i == entries.end()) {
			entries.insert(entries.begin(), Entry{ document, 1 });
		} else {
			++i->count;
			std::rotate(entries.begin(), i, i + 1);
		}
	}

	void remove(DocumentData *document) {
		std::erase_if(entries, [&](const Entry &entry) {
			return entry.document == document;
		});
	}

	[[nodiscard]] Sections sections(const auto &skip) const {
		constexpr auto kLimit = 40;
		constexpr auto kPopularThreshold = 10;
		auto ranked = std::vector<Entry>();
		for (const auto &entry : entries) {
			if (entry.count > kPopularThreshold && !skip(entry.document)) {
				ranked.push_back(entry);
			}
		}
		std::stable_sort(ranked.begin(), ranked.end(), [](
				const Entry &a,
				const Entry &b) {
			return a.count > b.count;
		});
		auto result = Sections();
		for (const auto &entry : ranked) {
			result.popular.push_back(entry.document);
			if (result.popular.size() == kLimit) {
				break;
			}
		}
		for (const auto &entry : entries) {
			if (!skip(entry.document)
				&& std::ranges::find(result.popular, entry.document)
					== result.popular.end()) {
				result.recent.push_back(entry.document);
				if (result.recent.size() == kLimit) {
					break;
				}
			}
		}
		return result;
	}
};

}
