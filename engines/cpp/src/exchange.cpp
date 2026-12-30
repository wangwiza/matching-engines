#include "matching/exchange.hpp"

#include <vector>

namespace matching {

CommandResult Exchange::add(SessionId owner, const std::string& symbol,
                            Side side, OrderId id, Price price,
                            Quantity quantity) {
  auto instrument = get_or_create(symbol);
  std::lock_guard<std::mutex> lock(instrument->mutex);
  return instrument->book.add(NewOrder{id, side, price, quantity, owner});
}

CommandResult Exchange::cancel(SessionId owner, const std::string& symbol,
                               OrderId id) {
  auto instrument = find(symbol);
  if (!instrument) {
    return {Status::NotFound, {}};
  }
  std::lock_guard<std::mutex> lock(instrument->mutex);
  return instrument->book.cancel(id, owner);
}

std::size_t Exchange::instrument_count() const {
  std::shared_lock<std::shared_mutex> lock(registry_mutex_);
  return instruments_.size();
}

bool Exchange::validate() const {
  std::vector<std::shared_ptr<Instrument>> snapshot;
  {
    std::shared_lock<std::shared_mutex> lock(registry_mutex_);
    snapshot.reserve(instruments_.size());
    for (const auto& entry : instruments_) {
      snapshot.push_back(entry.second);
    }
  }
  for (const auto& instrument : snapshot) {
    std::lock_guard<std::mutex> lock(instrument->mutex);
    if (!instrument->book.validate()) {
      return false;
    }
  }
  return true;
}

std::shared_ptr<Exchange::Instrument>
Exchange::get_or_create(const std::string& symbol) {
  {
    std::shared_lock<std::shared_mutex> lock(registry_mutex_);
    auto it = instruments_.find(symbol);
    if (it != instruments_.end()) {
      return it->second;
    }
  }

  std::unique_lock<std::shared_mutex> lock(registry_mutex_);
  auto it = instruments_.find(symbol);
  if (it != instruments_.end()) {
    return it->second;
  }
  auto instrument = std::make_shared<Instrument>();
  instruments_.emplace(symbol, instrument);
  return instrument;
}

std::shared_ptr<Exchange::Instrument>
Exchange::find(const std::string& symbol) const {
  std::shared_lock<std::shared_mutex> lock(registry_mutex_);
  auto it = instruments_.find(symbol);
  if (it == instruments_.end()) {
    return nullptr;
  }
  return it->second;
}

} // namespace matching
