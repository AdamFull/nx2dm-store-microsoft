#include "store_microsoft/store_microsoft_services.h"

#include "core/foundation/strings/format.h"

#include <winrt/Windows.Foundation.Collections.h>

#include <utility>

namespace nxm::store_microsoft {

// -- MicrosoftCore --------------------------------------------------------

bool MicrosoftCore::is_owned(const nx::string_view dlc_id) const {
  if (!m_platform.ready())
    return false;
  const nx::scoped_lock lock(m_license->mutex);
  if (dlc_id.empty())
    return m_license->base_active;
  for (const nx::string &id : m_license->owned_dlc_ids)
    if (id.view() == dlc_id)
      return true;
  return false;
}

nx::vector<nx::string> MicrosoftCore::owned_dlc_ids() const {
  const nx::scoped_lock lock(m_license->mutex);
  return m_license->owned_dlc_ids;
}

void MicrosoftCore::refresh_license() {
  if (!m_platform.ready())
    return;
  m_platform.context().GetAppLicenseAsync().Completed(
      [state = m_license](const winrt::Windows::Foundation::IAsyncOperation<
                          winrt::Windows::Services::Store::StoreAppLicense> &op,
                      const winrt::Windows::Foundation::AsyncStatus status) {
        if (status != winrt::Windows::Foundation::AsyncStatus::Completed)
          return;
        try {
          const winrt::Windows::Services::Store::StoreAppLicense license =
              op.GetResults();
          nx::vector<nx::string> owned_dlc_ids;
          for (const auto &entry : license.AddOnLicenses()) {
            if (entry.Value().IsActive())
              owned_dlc_ids.push_back(utf8_from_hstring(entry.Key()));
          }
          const nx::scoped_lock lock(state->mutex);
          state->base_active = license.IsActive();
          state->owned_dlc_ids = std::move(owned_dlc_ids);
        } catch (const winrt::hresult_error &) {
        }
      });
}

// -- MicrosoftIap ---------------------------------------------------------

nx::vector<store::StoreProduct> MicrosoftIap::products() const {
  const nx::scoped_lock lock(m_shared->mutex);
  return m_shared->products;
}

bool MicrosoftIap::purchase_pending() const {
  const nx::scoped_lock lock(m_shared->mutex);
  return m_shared->purchase_pending;
}

// A WinRT completion reassigns the purchase error on its own thread, so the
// view is of a copy only this call writes: it holds until the next call.
nx::string_view MicrosoftIap::purchase_error() const {
  const nx::scoped_lock lock(m_shared->mutex);
  m_purchase_error_read = m_shared->purchase_error;
  return m_purchase_error_read.view();
}

bool MicrosoftIap::purchase(const nx::string_view product_id) {
  if (!m_platform.ready())
    return false;
  const winrt::hstring store_id = hstring_from_utf8(product_id);
  {
    const nx::scoped_lock lock(m_shared->mutex);
    m_shared->purchase_pending = true;
    m_shared->purchase_error = nx::string{};
  }
  m_platform.context().RequestPurchaseAsync(store_id).Completed(
      [shared = m_shared](
          const winrt::Windows::Foundation::IAsyncOperation<
              winrt::Windows::Services::Store::StorePurchaseResult> &op,
          const winrt::Windows::Foundation::AsyncStatus status) {
        const nx::scoped_lock lock(shared->mutex);
        shared->purchase_pending = false;
        if (status != winrt::Windows::Foundation::AsyncStatus::Completed) {
          shared->purchase_error =
              nx::string("purchase request did not complete");
          return;
        }
        try {
          using winrt::Windows::Services::Store::StorePurchaseStatus;
          const winrt::Windows::Services::Store::StorePurchaseResult result =
              op.GetResults();
          switch (result.Status()) {
          case StorePurchaseStatus::Succeeded:
          case StorePurchaseStatus::AlreadyPurchased:
            break;
          default:
            shared->purchase_error = nx::format(
                "Microsoft Store error {}", static_cast<i32>(result.Status()));
          }
        } catch (const winrt::hresult_error &) {
          shared->purchase_error = nx::string("purchase request threw");
        }
      });
  return true;
}

void MicrosoftIap::refresh_products(const nx::vector<nx::string> &) {
  if (!m_platform.ready())
    return;
  const auto product_kinds = winrt::single_threaded_vector<winrt::hstring>(
      {L"Durable", L"Consumable", L"UnmanagedConsumable"});
  m_platform.context()
      .GetAssociatedStoreProductsAsync(product_kinds)
      .Completed(
          [shared = m_shared](
              const winrt::Windows::Foundation::IAsyncOperation<
                  winrt::Windows::Services::Store::StoreProductQueryResult> &op,
              const winrt::Windows::Foundation::AsyncStatus status) {
            if (status != winrt::Windows::Foundation::AsyncStatus::Completed)
              return;
            try {
              const winrt::Windows::Services::Store::StoreProductQueryResult
                  result = op.GetResults();
              nx::vector<store::StoreProduct> products;
              for (const auto &entry : result.Products()) {
                const winrt::Windows::Services::Store::StoreProduct &item =
                    entry.Value();
                store::StoreProduct product;
                product.id = utf8_from_hstring(item.StoreId());
                product.title = utf8_from_hstring(item.Title());
                product.price_display =
                    utf8_from_hstring(item.Price().FormattedPrice());
                products.push_back(std::move(product));
              }
              const nx::scoped_lock lock(shared->mutex);
              shared->products = std::move(products);
            } catch (const winrt::hresult_error &) {
            }
          });
}

}
