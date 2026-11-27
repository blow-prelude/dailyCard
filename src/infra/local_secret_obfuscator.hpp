#pragma once

#include "dailycard/pal/i_system_env.hpp"
#include <string>

namespace dailycard::infra {

class LocalSecretObfuscator final : public pal::ISecretObfuscator {
public:
    explicit LocalSecretObfuscator(std::string machineSalt = "dailycard-local-obf-v1");
    ~LocalSecretObfuscator() override = default;

    Result<std::string> protect(const std::string& plainText) const override;
    Result<std::string> unprotect(const std::string& cipherText) const override;

private:
    std::string salt_;
};

} // namespace dailycard::infra
